#include "oldhuds.h"
#include "gta_data.h"
#include "gta_font.h"
#include "gta_logic.h"
#include "gta_radar.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <thread>

/* gta san andreas hud, botox csgo gta_hud 1:1 ( gta_sa.exe 1.0 US CHud / CFont / CRadar ): clock = round clock, money / health / armor =
   cs2 values, wanted stars = round kills, zone name = place name, wasted on death, mission passed / failed on round win / loss, radar =
   cs2 overview with sa blips ( teammates only ). art + font widths = botox-assets gta/, cached under C:\botox-cs2\gta */
using namespace n_gta_logic;
namespace font = n_gta_font;
namespace data = n_gta_data;

namespace
{
	using n_oldhuds::now_ms;

	struct blip_t {
		float m_pos[ 3 ]{ };
	};

	struct snapshot_t {
		bool m_in_game = false;
		bool m_alive   = false;
		bool m_wasted  = false;
		bool m_free    = false;
		int m_team     = 0;

		int m_health = 0, m_armor = 0, m_money = 0, m_kills = 0;
		int m_def      = 0;
		bool m_knife   = false;
		int m_clip = 0, m_reserve = 0, m_clip_max = 0;
		bool m_scoped  = false;
		bool m_ducking = false;
		float m_counter = 0.f;
		int m_clock_ms  = -1;
		std::string m_zone{ };

		std::string m_map{ };
		float m_origin[ 3 ]{ };
		float m_yaw = 0.f, m_body_yaw = 0.f;
		std::vector< blip_t > m_blips{ };
		bool m_bomb = false, m_bomb_planted = false;
		float m_bomb_pos[ 3 ]{ };
	};

	std::mutex g_lock{ };
	snapshot_t g_snapshot{ };

	/* ---- assets ---- */
	constexpr int k_font_base   = data::k_hud_count;
	constexpr int k_icon_base   = k_font_base + 2;
	constexpr int k_cross_base  = k_icon_base + data::k_icons_count;
	constexpr int k_asset_count = k_cross_base + data::k_crosshairs_count;

	const data::file_t& asset( const int i )
	{
		if ( i < k_font_base )
			return data::k_hud[ i ];
		if ( i < k_icon_base )
			return data::k_fonts[ i - k_font_base ];
		if ( i < k_cross_base )
			return data::k_icons[ i - k_icon_base ];
		return data::k_crosshairs[ i - k_cross_base ];
	}

	std::atomic< int > s_load_state{ 0 };
	std::atomic< int > s_missing{ 0 };
	std::vector< std::vector< std::uint8_t > > s_files{ };

	struct texture_t {
		ID3D11ShaderResourceView* m_texture = nullptr;
		bool m_tried = false;
	};
	std::vector< texture_t > s_textures{ };

	std::string cache_path( const char* rel )
	{
		std::string p = std::string( n_oldhuds::k_cache_root ) + rel;
		std::replace( p.begin( ), p.end( ), '/', '\\' );
		return p;
	}

	void load_worker( )
	{
		std::atomic< int > next{ 0 };
		std::vector< std::thread > pool{ };
		for ( int t = 0; t < 8; ++t )
			pool.emplace_back( [ & ] {
				std::error_code ec{ };
				for ( int i; !g_ctx.m_unloading && ( i = next++ ) < k_asset_count; ) {
					const data::file_t& f  = asset( i );
					const std::string path = cache_path( f.m_path );
					/* a cached file of the wrong size ( older art, half write ) is fetched again */
					if ( std::filesystem::exists( path, ec ) && std::filesystem::file_size( path, ec ) == f.m_size )
						continue;
					if ( !n_oldhuds::download( std::string( data::k_raw_base ) + f.m_path, path ) )
						n_oldhuds::log( "gta: download failed %s", f.m_path );
				}
			} );
		for ( std::thread& t : pool )
			t.join( );

		std::vector< std::vector< std::uint8_t > > files( k_asset_count );
		int missing = 0;
		for ( int i = 0; i < k_asset_count; ++i ) {
			const std::string path = cache_path( asset( i ).m_path );
			if ( !n_oldhuds::read_file( path, files[ i ] ) || files[ i ].size( ) != asset( i ).m_size ) {
				files[ i ].clear( );
				DeleteFileA( path.c_str( ) );
				++missing;
			}
		}
		n_oldhuds::log( "gta: %d files, %d missing (%sgta)", k_asset_count, missing, n_oldhuds::k_cache_root );
		s_missing = missing;
		if ( missing == k_asset_count )
			s_load_state = 3;
		else {
			s_files      = std::move( files );
			s_load_state = 2;
		}
		--n_oldhuds::workers( );
	}

	int find( const data::file_t* list, const int count, const char* name )
	{
		for ( int i = 0; i < count; ++i )
			if ( std::strcmp( list[ i ].m_name, name ) == 0 )
				return i;
		return -1;
	}
	int hud_tex( const char* name ) { return find( data::k_hud, data::k_hud_count, name ); }
	int icon_tex( const char* model )
	{
		const int i = find( data::k_icons, data::k_icons_count, model );
		return i < 0 ? -1 : k_icon_base + i;
	}
	int cross_tex( const char* model )
	{
		const int i = find( data::k_crosshairs, data::k_crosshairs_count, model );
		return i < 0 ? -1 : k_cross_base + i;
	}

	/* render thread, lazy: png -> wic -> bgra */
	ID3D11ShaderResourceView* texture( const int i )
	{
		if ( i < 0 || i >= k_asset_count || s_load_state != 2 )
			return nullptr;
		if ( s_textures.size( ) != static_cast< std::size_t >( k_asset_count ) )
			s_textures.resize( k_asset_count );
		texture_t& t = s_textures[ i ];
		if ( !t.m_tried ) {
			t.m_tried = true;
			int w = 0, h = 0;
			std::vector< std::uint8_t > bgra{ };
			if ( n_oldhuds::decode_image( s_files[ i ], w, h, bgra ) )
				t.m_texture = n_oldhuds::make_texture( w, h, bgra.data( ) );
			else
				n_oldhuds::log( "gta: decode failed %s", asset( i ).m_path );
		}
		return t.m_texture;
	}

	/* ---- events: game thread writes, render thread drains ( both under g_lock ) ---- */
	struct events_t {
		std::string m_success{ };
		std::vector< std::pair< std::string, long long > > m_chat{ };
	} s_ev{ };

	const char* gxt( const char* key )
	{
		for ( int i = 0; i < data::k_gxt_count; ++i )
			if ( std::strcmp( data::k_gxt[ i ].m_key, key ) == 0 )
				return data::k_gxt[ i ].m_text;
		return "";
	}

	/* sa's font only maps printable ascii, cs2 place names are utf8 */
	std::string ascii( const std::string& s )
	{
		std::string out{ };
		for ( const char c : s )
			if ( c >= 32 && c < 127 )
				out += c;
		return out;
	}

	/* ---- render state ---- */
	snapshot_t s_s{ };
	struct draw_t {
		ImDrawList* m_list = nullptr;
		float m_w = 640.f, m_h = 448.f;
		float m_sx = 1.f, m_sy = 1.f;
		unsigned int m_frame = 0;
		float m_dt           = 0.f;
	} g{ };

	float sx( const float v ) { return v * g.m_sx; }
	float sy( const float v ) { return v * g.m_sy; }

	ImU32 col( const font::rgba_t& c ) { return IM_COL32( c.r, c.g, c.b, c.a ); }

	/* CSprite2d::Draw: uv (0,0) at (x1, y1), (1,1) at (x2, y2), mirrored when x1 > x2 / y1 > y2 */
	void sprite( const int tex, const float x1, const float y1, const float x2, const float y2, const font::rgba_t c = { } )
	{
		ID3D11ShaderResourceView* const t = texture( tex );
		if ( !t || !c.a )
			return;
		g.m_list->AddImageQuad( t, ImVec2( x1, y1 ), ImVec2( x2, y1 ), ImVec2( x2, y2 ), ImVec2( x1, y2 ), ImVec2( 0.f, 0.f ), ImVec2( 1.f, 0.f ), ImVec2( 1.f, 1.f ),
		                        ImVec2( 0.f, 1.f ), col( c ) );
	}

	/* CSprite::RenderOneXLUSprite: centre + half size, udir / vdir mirror */
	void xlu_sprite( const int tex, const float x, const float y, const float hw, const float hh, const bool udir, const bool vdir )
	{
		sprite( tex, udir ? x + hw : x - hw, vdir ? y + hh : y - hh, udir ? x - hw : x + hw, vdir ? y - hh : y + hh );
	}

	/* CSprite2d::DrawRect */
	void rect( const float x1, const float y1, const float x2, const float y2, const font::rgba_t c )
	{
		if ( c.a )
			g.m_list->AddRectFilled( ImVec2( std::min( x1, x2 ), std::min( y1, y2 ) ), ImVec2( std::max( x1, x2 ), std::max( y1, y2 ) ), col( c ) );
	}

	/* CSprite2d::DrawBarChart 0x728640 ( no progressAdd, no percentage, black border ) */
	void bar_chart( const float x, const float y, const int width, const int height, float progress, const font::rgba_t c )
	{
		progress           = std::clamp( progress, 0.f, 100.f );
		const float end_x  = x + static_cast< float >( width );
		const float curr_x = std::min( x + static_cast< float >( width ) * progress / 100.f, end_x );
		const float h      = static_cast< float >( height );
		rect( x, y, curr_x, y + h, c );
		rect( curr_x, y, end_x, y + h,
		      { static_cast< std::uint8_t >( c.r / 2.f ), static_cast< std::uint8_t >( c.g / 2.f ), static_cast< std::uint8_t >( c.b / 2.f ), c.a } );
		const float bw = sx( 2.f ), bh = sy( 2.f );
		const font::rgba_t black{ 0, 0, 0, c.a };
		rect( x, y, end_x, y + bh, black );
		rect( x, y + h - bh, end_x, y + h, black );
		rect( x, y, x + bw, y + h, black );
		rect( end_x - bw, y, end_x, y + h, black );
	}

	/* CFont, one call = one SA PrintString / PrintStringFromBottom */
	void text( font::details_t& d, const float x, const float y, const char* s, const bool from_bottom = false )
	{
		std::vector< font::quad_t > quads{ };
		font::context_t ctx{ };
		ctx.m_w   = g.m_w;
		ctx.m_h   = g.m_h;
		ctx.m_out = &quads;
		if ( from_bottom )
			font::print_from_bottom( ctx, d, x, y, s );
		else
			font::print( ctx, d, x, y, s );
		for ( const font::quad_t& q : quads ) {
			ID3D11ShaderResourceView* const t = texture( k_font_base + q.m_texture );
			if ( !t || !q.m_color.a )
				continue;
			g.m_list->AddImageQuad( t, ImVec2( q.m_x[ 0 ], q.m_y[ 0 ] ), ImVec2( q.m_x[ 1 ], q.m_y[ 1 ] ), ImVec2( q.m_x[ 2 ], q.m_y[ 2 ] ), ImVec2( q.m_x[ 3 ], q.m_y[ 3 ] ),
			                        ImVec2( q.m_u[ 0 ], q.m_v[ 0 ] ), ImVec2( q.m_u[ 1 ], q.m_v[ 1 ] ), ImVec2( q.m_u[ 2 ], q.m_v[ 2 ] ), ImVec2( q.m_u[ 3 ], q.m_v[ 3 ] ),
			                        col( q.m_color ) );
		}
	}

	font::details_t fresh( )
	{
		font::details_t d{ };
		d.m_wrap_end = d.m_centre_x = g.m_w;
		return d;
	}

	/* ---- render-side state that lives across frames ---- */
	int s_display_money        = 0;
	bool s_money_init          = false;
	unsigned int s_money_frame = 0;
	int s_last_wanted          = 0;
	long long s_wanted_change  = -100000;
	zone_t s_zone{ };
	wasted_t s_wasted{ };
	success_t s_success{ };

	struct chat_entry_t {
		std::string m_text;
		long long m_ms;
	};
	std::vector< chat_entry_t > s_chat{ };
	constexpr int k_chat_lines      = 8;
	constexpr long long k_chat_life = 12000;

	/* ---- chat ( no sa twin ): DrawSubtitles 0x58C250 look, stacked upward above the radar disc, newest lowest, 12 s then 1 s fade ---- */
	void draw_chat( )
	{
		const long long now = now_ms( );
		const float x       = sx( 36.f );
		float bottom        = g.m_h - sy( 108.f + 40.f );
		const auto style    = [ & ]( std::uint8_t a, bool one_line ) {
            font::details_t d = fresh( );
            d.set_style( font::font_subtitles );
            d.m_prop = true;
            d.set_align( font::align_left );
            d.m_wrap_end = one_line ? g.m_w * 4.f : x + sx( 260.f );
            d.m_scale_x = sx( 0.2f ), d.m_scale_y = sy( 0.45f );
            d.set_drop_shadow( 1 );
            d.m_drop_color = { 0, 0, 0, a };
            d.m_color      = font::hud_rgba( font::hud_light_gray, a );
            return d;
		};
		const auto stack = [ & ]( const char* s, std::uint8_t a, bool one_line ) {
			font::details_t d = style( a, one_line );
			font::context_t ctx{ };
			ctx.m_w = g.m_w, ctx.m_h = g.m_h;
			bottom -= font::height( d ) * static_cast< float >( font::process_string( ctx, d, false, x, bottom, s ) );
			text( d, x, bottom, s );
		};
		int shown = 0;
		for ( auto it = s_chat.rbegin( ); it != s_chat.rend( ) && shown < k_chat_lines; ++it, ++shown ) {
			const long long age = now - it->m_ms;
			if ( age > k_chat_life )
				break;
			const float fade = std::clamp( static_cast< float >( k_chat_life - age ) / 1000.f, 0.f, 1.f );
			stack( it->m_text.c_str( ), static_cast< std::uint8_t >( ftol( 255.f * fade ) ), false );
		}
	}

	/* ---- DrawCrossHairs 0x58E020 ---- */
	void draw_crosshair( )
	{
		if ( !s_s.m_alive )
			return;
		const sa_weapon_t& w = sa_weapon( s_s.m_def, s_s.m_knife );
		/* any cs2 scope = MODE_SNIPER with the sniper's CROSSHAIR texture: 4 mirrored 210 x 210 quarters round the centre */
		if ( s_s.m_scoped ) {
			const int t    = cross_tex( "sniper" );
			const float cw = sx( 210.f ), ch = sy( 210.f );
			const float cx = g.m_w / 2.f, cy = g.m_h / 2.f;
			xlu_sprite( t, cx - cw / 2.f, cy - ch / 2.f, cw / 2.f, ch / 2.f, false, false );
			xlu_sprite( t, cx + cw / 2.f, cy - ch / 2.f, cw / 2.f, ch / 2.f, true, false );
			xlu_sprite( t, cx - cw / 2.f, cy + ch / 2.f, cw / 2.f, ch / 2.f, false, true );
			xlu_sprite( t, cx + cw / 2.f, cy + ch / 2.f, cw / 2.f, ch / 2.f, true, true );
			/* not in the exe ( user ask ): the 420 x 420 scope leaves the sides open, black like its corners */
			const font::rgba_t black{ 0, 0, 0, 255 };
			rect( 0.f, 0.f, cx - cw, g.m_h, black );
			rect( cx + cw, 0.f, g.m_w, g.m_h, black );
			rect( cx - cw, 0.f, cx + cw, cy - ch, black );
			rect( cx - cw, cy + ch, cx + cw, g.m_h, black );
			return;
		}
		if ( !circle_crosshair( w ) )
			return;
		const float r  = weapon_radius( w, s_s.m_counter, s_s.m_ducking );
		const float cx = g.m_w / 2.f, cy = g.m_h / 2.f;
		if ( r == 0.2f )
			rect( cx - 1.f, cy - 1.f, cx + 1.f, cy + 1.f, { 255, 255, 255, 255 } );
		const int t    = hud_tex( "sitem16" );
		const float ha = sx( 64.f ) * r * 0.5f, hb = sy( 64.f ) * r * 0.5f;
		sprite( t, cx - ha, cy - hb, cx, cy );
		sprite( t, cx + ha, cy - hb, cx, cy );
		sprite( t, cx - ha, cy + hb, cx, cy );
		sprite( t, cx + ha, cy + hb, cx, cy );
	}

	/* ---- DrawPlayerInfo 0x58EAF0 ---- */
	constexpr int k_max_health = 100;

	void draw_player_info( )
	{
		const float w = g.m_w;
		char buf[ 32 ]{ };

		{
			if ( s_s.m_clock_ms >= 0 )
				clock_text( s_s.m_clock_ms, buf, sizeof( buf ) );
			else {
				const std::time_t now = std::time( nullptr );
				std::tm tm{ };
				localtime_s( &tm, &now );
				sprintf_s( buf, "%02d:%02d", tm.tm_hour, tm.tm_min );
			}
			font::details_t d = fresh( );
			d.m_scale_x = sx( 0.55f ), d.m_scale_y = sy( 1.1f );
			d.m_prop = false;
			d.set_style( font::font_pricedown );
			d.set_align( font::align_right );
			d.m_right_wrap = 0.f;
			d.set_edge( 2 );
			d.m_drop_color = { 0, 0, 0, 255 };
			d.m_color      = font::hud_rgba( font::hud_light_gray, 255 );
			text( d, w - sx( 32.f ), sy( 22.f ), buf );
		}

		{
			const int x = ftol( w - sx( 141.f ) ), y = ftol( y_for_health( sy( 77.f ), sy( 10.f ), k_max_health ) );
			if ( !( s_s.m_health < 10 && each_frames( g.m_frame, 8 ) ) ) {
				const float x109 = sx( 109.f );
				const int width  = health_bar_width( x109, k_max_health );
				bar_chart( x109 - static_cast< float >( width ) + static_cast< float >( x ), static_cast< float >( y ), width, static_cast< std::uint8_t >( sy( 9.f ) ),
				           static_cast< float >( s_s.m_health ) * 100.f / static_cast< float >( k_max_health ), font::hud_rgba( font::hud_red, 255 ) );
			}
		}
		if ( s_s.m_armor > 1 ) {
			const int x = ftol( w - sx( 94.f ) ), y = ftol( y_for_health( sy( 48.f ), sy( 3.f ), k_max_health ) );
			bar_chart( static_cast< float >( x ), static_cast< float >( y ), static_cast< unsigned short >( sx( 62.f ) ), static_cast< std::uint8_t >( sy( 9.f ) ),
			           static_cast< float >( s_s.m_armor ), font::hud_rgba( font::hud_light_gray, 255 ) );
		}

		{
			if ( !s_money_init )
				s_display_money = s_s.m_money, s_money_init = true, s_money_frame = g.m_frame;
			for ( int n = 0; s_money_frame != g.m_frame && n < 300; ++n, ++s_money_frame )
				s_display_money = money_step( s_display_money, s_s.m_money );
			s_money_frame     = g.m_frame;
			const bool red    = money_text( s_display_money, buf, sizeof( buf ) );
			font::details_t d = fresh( );
			d.m_color         = font::hud_rgba( red ? font::hud_red : font::hud_green, 255 );
			d.m_prop          = false;
			d.m_scale_x = sx( 0.55f ), d.m_scale_y = sy( 1.1f );
			d.set_align( font::align_right );
			d.m_right_wrap = 0.f;
			d.set_style( font::font_pricedown );
			d.set_drop_shadow( 0 );
			d.set_edge( 2 );
			d.m_drop_color = { 0, 0, 0, 255 };
			text( d, w - sx( 32.f ), y_for_health( sy( 89.f ), sy( 12.f ), k_max_health ), buf );
		}

		{
			const sa_weapon_t& wp = sa_weapon( s_s.m_def, s_s.m_knife );
			const float x0 = static_cast< float >( ftol( w - ( sx( 32.f ) + w * 0.17343046f ) ) ), y0 = static_cast< float >( ftol( sy( 20.f ) ) );
			const float iw = sx( 47.f ), ih = sy( 58.f );
			if ( !wp.m_model[ 0 ] )
				sprite( hud_tex( "fist" ), x0, y0, x0 + iw, y0 + ih );
			else
				xlu_sprite( icon_tex( wp.m_model ), x0 + iw / 2.f, y0 + ih / 2.f, iw / 2.f, ih / 2.f, false, false );

			if ( ammo_text( wp, s_s.m_clip, s_s.m_reserve, s_s.m_clip_max, buf, sizeof( buf ) ) ) {
				const int ax = ftol( w - ( w * 0.17343046f + sx( 32.f ) ) + sx( 47.f ) * 0.5f ), ay = ftol( sy( 20.f ) + sy( 43.f ) );
				font::details_t d = fresh( );
				d.m_scale_x = sx( 0.3f ), d.m_scale_y = sy( 0.7f );
				d.set_align( font::align_center );
				d.m_centre_x = sy( 640.f );
				d.m_prop     = true;
				d.set_edge( 1 );
				d.m_drop_color = { 0, 0, 0, 255 };
				d.set_style( font::font_subtitles );
				d.m_color = font::hud_rgba( font::hud_light_blue, 255 );
				text( d, static_cast< float >( ax ), static_cast< float >( ay ), buf );
			}
		}
	}

	/* ---- DrawWanted 0x58D9A0: six "]" gothic stars right to left ---- */
	void draw_wanted( )
	{
		const int level     = std::clamp( s_s.m_kills, 0, 6 );
		const bool changed  = level != s_last_wanted;
		const long long now = now_ms( );
		if ( changed )
			s_last_wanted = level, s_wanted_change = now;
		if ( level <= 0 || changed )
			return;
		const bool recent = now <= s_wanted_change + 2000;
		float x           = g.m_w - sx( 29.f );
		const float y     = y_for_health( sy( 114.f ), sy( 12.f ), k_max_health );
		for ( int i = 0; i < 6; ++i, x -= sx( 18.f ) ) {
			const int kind = wanted_star( i, level, 0, recent, g.m_frame );
			if ( !kind )
				continue;
			font::details_t d = fresh( );
			d.set_align( font::align_right );
			d.m_prop = true;
			d.set_style( font::font_gothic );
			d.set_edge( 1 );
			d.m_drop_color = { 0, 0, 0, 255 };
			d.m_scale_x = sx( 0.605f ), d.m_scale_y = sy( 1.21f );
			if ( kind == 3 ) {
				d.set_edge( 0 );
				d.m_color   = { 0, 0, 0, static_cast< std::uint8_t >( ftol( 255.f * 0.7f ) ) };
				d.m_scale_x = sx( 0.605f ) * 1.2f, d.m_scale_y = sy( 1.21f ) * 1.2f;
				text( d, x, y - sy( 1.f ) * 2.f, "]" );
				continue;
			}
			font::rgba_t gold = font::hud_rgba( font::hud_gold, 255 );
			if ( kind == 2 )
				gold = { static_cast< std::uint8_t >( ftol( gold.r * 0.8f ) ), static_cast< std::uint8_t >( ftol( gold.g * 0.8f ) ),
					     static_cast< std::uint8_t >( ftol( gold.b * 0.8f ) ), 255 };
			d.m_color = gold;
			text( d, x, y, "]" );
		}
	}

	/* ---- DrawSuccessFailedMessage 0x58C6A0 + DrawBustedWastedMessage 0x58CA50 ---- */
	void draw_big_messages( )
	{
		{
			int lines = 1;
			for ( const char* p = s_success.m_text; ( p = std::strstr( p, "~n~" ) ) != nullptr; p += 3 )
				++lines;
			float alpha = 0.f;
			if ( s_success.step( g.m_w, g.m_h, g.m_sy, g.m_dt, lines, alpha ) && s_success.m_text[ 0 ] ) {
				const auto a      = static_cast< std::uint8_t >( ftol( alpha ) );
				font::details_t d = fresh( );
				d.m_scale_x = sx( 1.3f ), d.m_scale_y = sy( 1.8f );
				d.m_prop    = true;
				d.m_justify = false;
				d.set_align( font::align_center );
				d.m_centre_x = sx( 590.f );
				d.set_style( font::font_pricedown );
				d.set_edge( 2 );
				d.m_drop_color = { 0, 0, 0, a };
				d.m_color      = font::hud_rgba( font::hud_gold, a );
				text( d, static_cast< float >( static_cast< int >( g.m_w ) / 2 ), s_success.m_y, s_success.m_text );
			}
		}
		{
			const bool arming = s_wasted.m_on && s_wasted.m_x == 0.f;
			const float alpha = s_wasted.step( g.m_dt );
			if ( arming )
				s_zone.m_state = name_dont_show;
			if ( alpha >= 0.f ) {
				const auto a      = static_cast< std::uint8_t >( ftol( alpha ) );
				font::details_t d = fresh( );
				d.m_scale_x = sx( 2.1f ), d.m_scale_y = sy( 2.1f );
				d.m_prop    = true;
				d.m_justify = false;
				d.set_align( font::align_center );
				d.set_style( font::font_gothic );
				d.set_edge( 3 );
				d.m_drop_color = { 0, 0, 0, a };
				d.m_color      = font::hud_rgba( font::hud_light_gray, a );
				text( d, g.m_w / 2.f, static_cast< float >( static_cast< int >( g.m_h ) / 2 ) - sy( 30.f ), gxt( "DEAD" ), true );
			}
		}
	}

	/* ---- CHud::DrawRadar 0x58A330: map ( 24-gon mask ), disc ring, north, icon blips, trace blips, arrow ---- */
	void draw_radar( )
	{
		namespace rd = n_gta_radar;
		rd::radar_t r{ };
		r.m_cx = sx( 87.f ), r.m_cy = g.m_h - sy( 66.f ), r.m_rx = sx( 47.f ), r.m_ry = sy( 38.f );
		r.m_ox = s_s.m_origin[ 0 ], r.m_oy = s_s.m_origin[ 1 ];
		r.m_range = 180.f * std::clamp( GET_VARIABLE( g_variables.m_gta_hud_radar_units, float ), 1.f, 100.f );
		r.set_yaw( s_s.m_yaw );

		ImDrawList* const l         = g.m_list;
		const ImDrawListFlags flags = l->Flags;
		l->Flags &= ~ImDrawListFlags_AntiAliasedFill;
		const auto poly = [ & ]( const rd::vec_t* p, int n, font::rgba_t c ) {
			ImVec2 v[ 32 ];
			for ( int i = 0; i < n && i < 32; ++i )
				v[ i ] = ImVec2( p[ i ].x, p[ i ].y );
			l->AddConvexPolyFilled( v, std::min( n, 32 ), col( c ) );
		};

		/* map: out-of-world sea first, the overview clipped to the mask on top */
		static const std::vector< rd::vec_t > mask = rd::mask_polygon( );
		{
			std::vector< rd::vec_t > screen{ };
			for ( const rd::vec_t& m : mask )
				screen.push_back( r.to_screen( m ) );
			poly( screen.data( ), static_cast< int >( screen.size( ) ), { 111, 137, 170, 255 } );
		}
		const n_oldhuds::overview_t ov            = n_oldhuds::overview( );
		ID3D11ShaderResourceView* const overview = ov.m_have && ov.m_map == s_s.m_map ? n_oldhuds::overview_texture( ) : nullptr;
		if ( overview ) {
			const float span = 1024.f * ov.m_scale, px = ov.m_pos_x, py = ov.m_pos_y;
			const std::vector< rd::vec_t > quad = { r.to_radar( px, py ), r.to_radar( px + span, py ), r.to_radar( px + span, py - span ), r.to_radar( px, py - span ) };
			const std::vector< rd::vec_t > cut  = rd::clip( quad, mask );
			if ( cut.size( ) >= 3 ) {
				const int n = static_cast< int >( cut.size( ) );
				l->PushTextureID( overview );
				l->PrimReserve( ( n - 2 ) * 3, n );
				const ImDrawIdx base = static_cast< ImDrawIdx >( l->_VtxCurrentIdx );
				for ( const rd::vec_t& c : cut ) {
					const rd::vec_t w = r.to_world( c ), s = r.to_screen( c );
					l->PrimWriteVtx( ImVec2( s.x, s.y ), ImVec2( ( w.x - px ) / span, ( py - w.y ) / span ), IM_COL32_WHITE );
				}
				for ( int i = 1; i + 1 < n; ++i ) {
					l->PrimWriteIdx( base );
					l->PrimWriteIdx( static_cast< ImDrawIdx >( base + i ) );
					l->PrimWriteIdx( static_cast< ImDrawIdx >( base + i + 1 ) );
				}
				l->PopTextureID( );
			}
		}

		/* disc ring: radardisc tinted black, uv (1,1) on the centre, mirrored per quadrant */
		{
			const int disc = hud_tex( "radardisc" );
			const font::rgba_t black{ 0, 0, 0, 255 };
			const float x36 = sx( 36.f ), x87 = sx( 87.f ), x138 = sx( 138.f );
			const float y108 = g.m_h - sy( 108.f ), y66 = g.m_h - sy( 66.f ), y24 = g.m_h - sy( 24.f );
			sprite( disc, x36, y108, x87, y66, black );
			sprite( disc, x138, y108, x87, y66, black );
			sprite( disc, x36, y24, x87, y66, black );
			sprite( disc, x138, y24, x87, y66, black );
		}

		const float iw = static_cast< float >( ftol( sx( 8.f ) ) ), ih = static_cast< float >( ftol( sy( 8.f ) ) );
		const auto icon = [ & ]( const char* name, float wx, float wy ) {
			rd::vec_t p = r.to_radar( wx, wy );
			rd::limit( p );
			const rd::vec_t s = r.to_screen( p );
			sprite( hud_tex( name ), s.x - iw, s.y - ih, s.x + iw, s.y + ih );
		};
		icon( "radar_north", r.m_ox, r.m_oy + r.m_range * 1.41421f );
		if ( s_s.m_bomb )
			icon( s_s.m_bomb_planted ? "radar_fire" : "radar_flag", s_s.m_bomb_pos[ 0 ], s_s.m_bomb_pos[ 1 ] );

		/* trace blips: teammates = recruited homies ( grove 70,200,0, size 2 ). enemy blips ( script threat ) not ported */
		for ( const blip_t& b : s_s.m_blips ) {
			rd::vec_t p = r.to_radar( b.m_pos[ 0 ], b.m_pos[ 1 ] );
			rd::limit( p );
			const rd::vec_t s       = r.to_screen( p );
			const int height        = rd::height_of( b.m_pos[ 2 ] - s_s.m_origin[ 2 ] );
			const rd::shape_t outer = rd::trace_shape( s.x, s.y, 2, height, true, g.m_sx, g.m_sy );
			const rd::shape_t inner = rd::trace_shape( s.x, s.y, 2, height, false, g.m_sx, g.m_sy );
			poly( outer.m_p, outer.m_n, { 0, 0, 0, 255 } );
			poly( inner.m_p, inner.m_n, { 70, 200, 0, 255 } );
		}

		/* player arrow last: radar_centre, half-diagonal (int)SX(8) on both axes */
		{
			rd::vec_t c = r.to_radar( r.m_ox, r.m_oy );
			rd::limit( c );
			const rd::vec_t p = r.to_screen( c );
			const float wh    = static_cast< float >( static_cast< unsigned int >( sx( 8.f ) ) );
			rd::vec_t v[ 4 ]{ };
			rd::rotating_quad( p.x, p.y, rd::arrow_angle( s_s.m_body_yaw, r ), wh, wh, v );
			if ( ID3D11ShaderResourceView* const t = texture( hud_tex( "radar_centre" ) ) )
				l->AddImageQuad( t, ImVec2( v[ 0 ].x, v[ 0 ].y ), ImVec2( v[ 1 ].x, v[ 1 ].y ), ImVec2( v[ 2 ].x, v[ 2 ].y ), ImVec2( v[ 3 ].x, v[ 3 ].y ), ImVec2( 0.f, 0.f ),
				                 ImVec2( 1.f, 0.f ), ImVec2( 1.f, 1.f ), ImVec2( 0.f, 1.f ), IM_COL32_WHITE );
		}
		l->Flags = flags;
	}

	/* ---- DrawAreaName 0x58AA50 ---- */
	void draw_area_name( )
	{
		const float alpha = s_zone.step( s_s.m_zone.c_str( ), static_cast< int >( g.m_dt ), s_wasted.showing( ) );
		if ( alpha < 0.f || !s_zone.m_print[ 0 ] )
			return;
		const auto a      = static_cast< std::uint8_t >( ftol( alpha ) );
		font::details_t d = fresh( );
		d.m_prop    = true;
		d.m_scale_x = sx( 1.2f ), d.m_scale_y = sy( 1.9f );
		d.set_edge( 2 );
		d.set_align( font::align_right );
		d.m_right_wrap = sx( 180.f );
		d.m_drop_color = { 0, 0, 0, a };
		d.set_style( font::font_gothic );
		d.m_color = font::hud_rgba( font::hud_light_blue, a );
		text( d, g.m_w - sx( 32.f ), ( g.m_h - sy( 104.f ) ) + sy( 76.f ), s_zone.m_print, true );
	}

	long long s_last_render = 0;
}

/* ---- game thread ---- */

bool n_oldhuds::gta::enabled( ) { return GET_VARIABLE( g_variables.m_gta_hud, bool ) && !g_ctx.m_unloading; }

/* fonts are what every element needs; without them the stock hud stays */
bool n_oldhuds::gta::ready( ) { return enabled( ) && s_load_state == 2 && !s_files[ k_font_base ].empty( ) && !s_files[ k_font_base + 1 ].empty( ); }

void n_oldhuds::gta::paint( )
{
	const bool on = enabled( );
	if ( on && s_load_state == 0 ) {
		s_load_state = 1;
		++workers( );
		std::thread( load_worker ).detach( );
	}

	subject_t sub{ };
	snapshot_t s{ };
	s.m_in_game = on && subject( sub ) && convar_int( "cl_drawhud", 1 ) != 0;
	if ( !s.m_in_game ) {
		std::lock_guard lock( g_lock );
		g_snapshot = std::move( s );
		return;
	}

	s.m_team = team( sub.m_local_controller );
	s.m_map  = map( );
	if ( !sub.m_local_alive && !sub.m_following ) {
		if ( ( s.m_team == 2 || s.m_team == 3 ) && sub.m_obs_mode <= obs_freezecam )
			s.m_wasted = true;
		else
			s.m_free = true;
	}
	C_BaseEntity* const subject_pawn = sub.m_pawn;
	void* const subject_controller   = sub.m_controller;
	s.m_alive   = subject_pawn && subject_pawn->GetHealth( ) > 0 && ( sub.m_following || sub.m_local_alive );
	s.m_health  = subject_pawn ? std::clamp( subject_pawn->GetHealth( ), 0, 100 ) : 0;
	s.m_armor   = std::clamp( get< int >( subject_pawn, "C_CSPlayerPawn", "m_ArmorValue" ), 0, 100 );
	s.m_money   = get< int >( get< void* >( subject_controller, "CCSPlayerController", "m_pInGameMoneyServices" ), "CCSPlayerController_InGameMoneyServices", "m_iAccount" );
	s.m_kills   = get< int >( get< void* >( subject_controller, "CCSPlayerController", "m_pActionTrackingServices" ), "CCSPlayerController_ActionTrackingServices",
	                          "m_iNumRoundKills" );
	s.m_scoped  = get< bool >( subject_pawn, "C_CSPlayerPawn", "m_bIsScoped" );
	s.m_ducking = get< bool >( get< void* >( subject_pawn, "C_BasePlayerPawn", "m_pMovementServices" ), "CCSPlayer_MovementServices", "m_bDucked" );
	s.m_zone    = ascii( place( subject_pawn ) );

	std::uint32_t active = 0;
	for ( const n_oldhuds::weapon_t& w : weapons( subject_pawn, active ) ) {
		if ( w.m_handle != active )
			continue;
		s.m_def      = w.m_def;
		s.m_knife    = is_knife( w.m_def );
		s.m_clip     = w.m_clip;
		s.m_reserve  = w.m_reserve;
		s.m_clip_max = w.m_clip_max;
		if ( is_grenade( w.m_def ) )
			s.m_reserve = std::max( ammo( subject_pawn, w.m_ammo_type ), 1 );
		else if ( w.m_def == 49 )
			s.m_reserve = 1;
		/* m_fAttackButtonCounter stand-in: accuracy penalty over the standing inaccuracy, 0.25 per step, capped 4 */
		if ( subject_pawn == sub.m_local_pawn ) {
			const float stand = std::max( w.m_inaccuracy_stand, 0.0001f );
			s.m_counter       = std::clamp( w.m_accuracy_penalty / stand * 0.25f, 0.f, 4.f );
		}
	}

	origin( subject_pawn, s.m_origin );
	const view_t v = view( );
	/* radar turns with the rendered camera, arrow = body: in-eye = target eyes, chase = our view angles */
	s.m_body_yaw = subject_pawn == sub.m_local_pawn ? v.m_angles[ 1 ] : eye_yaw( subject_pawn );
	s.m_yaw      = subject_pawn == sub.m_local_pawn || sub.m_obs_mode == obs_chase ? v.m_angles[ 1 ] : s.m_body_yaw;
	const int subject_team = team( subject_pawn );
	for ( int i = 1; i <= 64; ++i ) {
		CCSPlayerController* const c = controller( i );
		if ( !c || team( c ) != subject_team || !get< bool >( c, "CCSPlayerController", "m_bPawnIsAlive" ) )
			continue;
		C_BaseEntity* const p = player_pawn( c );
		blip_t b{ };
		if ( !p || p == subject_pawn || dormant( p ) || !origin( p, b.m_pos ) )
			continue;
		s.m_blips.push_back( b );
	}

	/* clock: bomb timer while planted, else round time left, warmup countdown */
	const float now_game = curtime( );
	const bomb_t bomb_state = bomb( );
	if ( bomb_state.m_have ) {
		if ( bomb_state.m_planted ) {
			s.m_bomb = s.m_bomb_planted = true;
			s.m_clock_ms                = static_cast< int >( std::max( bomb_state.m_blow - now_game, 0.f ) * 1000.f );
		}
		else
			/* carried / dropped: only the side that knows it ( sa shows what the player knows ) */
			s.m_bomb = subject_team == 2 && ( !bomb_state.m_owner || team( bomb_state.m_owner ) == subject_team );
		std::memcpy( s.m_bomb_pos, bomb_state.m_pos, sizeof( s.m_bomb_pos ) );
	}
	if ( s.m_clock_ms < 0 ) {
		const rules_t r = rules( );
		if ( r.m_valid )
			s.m_clock_ms = round_clock_ms( r.m_warmup, r.m_warmup_end, r.m_round_time, r.m_round_start, now_game );
		static int s_logged = -2;
		const int state     = !r.m_valid ? -1 : ( r.m_warmup ? 1 : 0 ) | ( r.m_round_time > 0 ? 2 : 0 ) | ( s.m_clock_ms > 0 ? 4 : 0 ) | ( s.m_clock_ms < 0 ? 8 : 0 );
		if ( state != s_logged ) {
			s_logged = state;
			log( "gta clock: rules %d warmup %d wend %.1f round %d start %.1f now %.1f -> %d ms", r.m_valid ? 1 : 0, r.m_warmup ? 1 : 0, r.m_warmup_end, r.m_round_time,
			     r.m_round_start, now_game, s.m_clock_ms );
		}
	}

	std::lock_guard lock( g_lock );
	g_snapshot = std::move( s );
}

void n_oldhuds::gta::event( void* event, const char* name )
{
	if ( !enabled( ) || std::strcmp( name, "round_end" ) )
		return;
	/* reason 16 = game commencing, 10 = draw: no mission result */
	const int reason = event_int( event, "reason" ), winner = event_int( event, "winner" );
	const int local_team = team( CCSPlayerController::GetLocalPlayer( ) );
	if ( reason == 16 || reason == 10 || ( local_team != 2 && local_team != 3 ) || ( winner != 2 && winner != 3 ) )
		return;
	std::lock_guard lock( g_lock );
	s_ev.m_success = gxt( winner == local_team ? "M_PASSR" : "M_FAIL" );
}

void n_oldhuds::gta::level( ) { }

/* chat lines -> CFont lines */
void n_oldhuds::gta::chat( const char* text, const int sender, const bool html )
{
	if ( !enabled( ) || !text || !*text )
		return;
	const int sender_team = !html && sender > 0 && sender <= 64 ? team( controller( sender ) ) : 0;
	std::string line      = chat_line( text, html, sender_team );
	std::lock_guard lock( g_lock );
	if ( s_ev.m_chat.size( ) >= static_cast< std::size_t >( k_chat_lines ) )
		s_ev.m_chat.erase( s_ev.m_chat.begin( ) );
	s_ev.m_chat.emplace_back( std::move( line ), now_ms( ) );
}

/* ---- render thread ---- */

void n_oldhuds::gta::render( )
{
	if ( !enabled( ) )
		return;
	const long long now = now_ms( );
	g.m_dt              = s_last_render ? static_cast< float >( std::clamp< long long >( now - s_last_render, 0, 100 ) ) : 0.f;
	s_last_render       = now;
	g.m_frame           = frame_of( now );
	{
		std::lock_guard lock( g_lock );
		for ( auto& [ line, ms ] : s_ev.m_chat )
			s_chat.push_back( { std::move( line ), ms } );
		s_ev.m_chat.clear( );
		if ( s_chat.size( ) > static_cast< std::size_t >( k_chat_lines ) )
			s_chat.erase( s_chat.begin( ), s_chat.end( ) - k_chat_lines );
		if ( !g_snapshot.m_in_game )
			return;
		s_s = g_snapshot;
		if ( !s_ev.m_success.empty( ) )
			s_success.set( s_ev.m_success.c_str( ) ), s_ev.m_success.clear( );
	}
	if ( !ready( ) )
		return;

	const float w = g_ctx.m_width, h = g_ctx.m_height;
	if ( w <= 0.f || h <= 0.f )
		return;
	g.m_list = ImGui::GetBackgroundDrawList( );
	g.m_w    = w;
	g.m_h    = h;
	g.m_sx   = g.m_w / 640.f;
	g.m_sy   = g.m_h / 448.f;

	s_wasted.set( s_s.m_wasted );

	/* CHud::Draw order, then DrawAfterFade. spectating nobody: no player stats, the radar stays */
	if ( !s_s.m_free ) {
		draw_crosshair( );
		draw_player_info( );
		draw_wanted( );
	}
	draw_radar( );
	draw_big_messages( );
	draw_area_name( );
	draw_chat( );
	g.m_list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void n_oldhuds::gta::release( )
{
	for ( texture_t& t : s_textures ) {
		if ( t.m_texture )
			t.m_texture->Release( );
		t = { };
	}
}

/* ---- options ( visuals tab popup, render thread ) ---- */

void n_gta_hud::draw_options( )
{
	const int state = s_load_state;
	if ( state == 2 )
		ImGui::TextDisabled( s_missing ? "gta: %d files missing" : "gta: ready", s_missing.load( ) );
	else if ( state == 3 ) {
		ImGui::TextDisabled( "gta: download failed" );
		if ( ImGui::Button( "retry##gta", ImVec2( -1.f, 15.f ) ) )
			s_load_state = 0;
	}
	else
		ImGui::TextDisabled( "gta: loading" );
}
