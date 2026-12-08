#include "vp_impacts.h"
#include "vp_impacts_vpcf.h"
#include "../materials/materials.h"
#include "../misc/misc.h"
#include "../../renderer/drawing.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/math/math.h"

#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>

#pragma comment( lib, "winmm.lib" )

/* velocity core\features\misc\impl\impacts.cpp on botox infra ( hit / miss logs removed 12-08, particle tracer = bullet tracers style,
   death effect = death particles type ). not ported: CCSUsrMsg_ReportHit hook ( marker spot = own bullet_impact near the hit bone instead ),
   xdraw blur + glow layers ( glow = soft wide strokes ) */
namespace
{
	enum e_impact_type : int { impact_overlay = 0, impact_sparks, impact_both };
	enum e_marker_type : int { marker_classic = 0, marker_damage, marker_both };

	struct point_t {
		Vector3D m_position{ };
		float m_time = 0.f;
		int m_damage = 0;
	};

	std::mutex g_mutex;
	std::vector< point_t > g_markers{ }, g_boxes{ }, g_own_impacts{ };
	std::vector< Vector3D > g_buffered{ };
	int g_buffered_tick  = -1;
	Vector3D g_buffered_eye{ };
	std::atomic< float > g_hit_effect_time{ 0.f };

	float now( )
	{
		static const auto start = std::chrono::steady_clock::now( );
		return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
	}

	float dot( const Vector3D& a, const Vector3D& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	bool sane( const Vector3D& p )
	{
		return std::isfinite( p.x ) && std::isfinite( p.y ) && std::isfinite( p.z ) && std::fabs( p.x ) < 32768.f && std::fabs( p.y ) < 32768.f &&
		       std::fabs( p.z ) < 32768.f;
	}

	template< class T >
	void push_capped( std::vector< T >& list, T&& item, const std::size_t cap )
	{
		list.push_back( std::move( item ) );
		if ( list.size( ) > cap )
			list.erase( list.begin( ) );
	}

	Vector3D eye_of( C_BaseEntity* pawn )
	{
		CGameSceneNode* const node = pawn ? pawn->GetSceneNode( ) : nullptr;
		const Vector3D* const view = n_hud::field< Vector3D >( pawn, "C_BaseModelEntity", "m_vecViewOffset" );
		return node ? node->GetAbsOrigin( ) + ( view ? *view : Vector3D( ) ) : Vector3D( );
	}

	/* ---- output: sounds / particles ---- */

	/* velocity sound_type: shop click, home click, bell, killcard, bullet casing, coin pickup, item drop, popcan, key press, custom */
	constexpr const char* k_sounds[] = { "sounds/ui/panorama/mainmenu_press_shop_01", "sounds/ui/panorama/mainmenu_press_home_01", "sounds/training/timer_bell",
		                                 "sounds/ui/killcard_1", "sounds/weapons/fx/tink/bullet_casing_07", "sounds/ui/coin_pickup_01", "sounds/ui/item_drop",
		                                 "sounds/physics/metal/metal_popcan_impact_hard3", "sounds/weapons/c4/key_press7" };

	/* custom = wav in C:\botox-cs2\sounds ( botox hit sound folder ), 16 bit pcm scaled by volume, other formats played as is */
	void play_custom( const std::string& file, const float volume )
	{
		static std::vector< char > s_playing{ };
		if ( file.empty( ) )
			return;
		std::filesystem::path path = std::filesystem::path( reinterpret_cast< const char8_t* >( file.c_str( ) ) );
		if ( !path.is_absolute( ) )
			path = std::filesystem::path( L"C:\\botox-cs2\\sounds" ) / path;
		std::ifstream in( path, std::ios::binary );
		std::vector< char > wav( ( std::istreambuf_iterator< char >( in ) ), std::istreambuf_iterator< char >( ) );
		if ( wav.size( ) < 44 || std::memcmp( wav.data( ), "RIFF", 4 ) || std::memcmp( wav.data( ) + 8, "WAVE", 4 ) ) {
			static bool logged = false;
			if ( !std::exchange( logged, true ) )
				MESSAGE_ERROR( "[vp_impacts] death sound: %s missing or not a wav", path.string( ).c_str( ) );
			return;
		}

		const auto u16 = [ & ]( const std::size_t at ) {
			std::uint16_t v = 0;
			std::memcpy( &v, wav.data( ) + at, 2 );
			return static_cast< int >( v );
		};
		int tag = 0, bits = 0;
		const float scale = std::clamp( volume / 100.f, 0.f, 1.f );
		for ( std::size_t at = 12; at + 8 <= wav.size( ); ) {
			std::uint32_t chunk = 0;
			std::memcpy( &chunk, wav.data( ) + at + 4, 4 );
			const std::size_t body = at + 8;
			if ( !std::memcmp( wav.data( ) + at, "fmt ", 4 ) && body + 16 <= wav.size( ) ) {
				tag  = u16( body );
				bits = u16( body + 14 );
			} else if ( !std::memcmp( wav.data( ) + at, "data", 4 ) && tag == 1 && bits == 16 ) {
				const std::size_t end = ( std::min )( body + static_cast< std::size_t >( chunk ), wav.size( ) );
				for ( std::size_t i = body; i + 1 < end; i += 2 ) {
					std::int16_t sample = 0;
					std::memcpy( &sample, wav.data( ) + i, 2 );
					sample = static_cast< std::int16_t >( sample * scale );
					std::memcpy( wav.data( ) + i, &sample, 2 );
				}
			}
			at = body + chunk + ( chunk & 1 );
		}

		/* SND_MEMORY + SND_ASYNC reads the buffer while playing: stop first, then swap */
		PlaySoundW( nullptr, nullptr, 0 );
		s_playing = std::move( wav );
		PlaySoundW( reinterpret_cast< LPCWSTR >( s_playing.data( ) ), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT );
	}

	void play_death_sound( )
	{
		const int type     = GET_VARIABLE( g_variables.m_vp_impacts_death_sound_type, int );
		const float volume = GET_VARIABLE( g_variables.m_vp_impacts_death_sound_volume, float );
		if ( type == 9 ) {
			play_custom( GET_VARIABLE( g_variables.m_vp_impacts_death_sound_custom, std::string ), volume );
			return;
		}
		if ( type < 0 || type > 8 )
			return;
		const std::string command = std::format( "playvol {} {:.2f}", k_sounds[ type ], volume / 100.f );
		static bool logged        = false;
		if ( !std::exchange( logged, true ) )
			MESSAGE_INFO( "[vp_impacts] death sound: first '%s'", command.c_str( ) );
		n_misc_impl::exec_now( command.c_str( ) );
	}

	/* loose files under game\csgo load like precip's murky vpcf_c */
	bool write_vpcf( )
	{
		static int s_state = 0;
		if ( s_state )
			return s_state > 0;
		char module[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, module, MAX_PATH ) ) {
			s_state = -1;
			return false;
		}
		const std::filesystem::path dir = std::filesystem::path( module ).parent_path( ).parent_path( ).parent_path( );
		const struct {
			const char* m_name;
			const unsigned char* m_data;
			std::size_t m_size;
		} files[] = { { "particles/botox/vp_sparks.vpcf_c", n_vp_impacts_vpcf::k_sparks, sizeof( n_vp_impacts_vpcf::k_sparks ) },
			          { "particles/botox/vp_tracer.vpcf_c", n_vp_impacts_vpcf::k_tracer, sizeof( n_vp_impacts_vpcf::k_tracer ) },
			          { "particles/botox/vp_fade.vpcf_c", n_vp_impacts_vpcf::k_fade, sizeof( n_vp_impacts_vpcf::k_fade ) } };
		bool ok = true;
		std::error_code error;
		for ( const auto& file : files ) {
			const std::filesystem::path target = dir / file.m_name;
			std::filesystem::create_directories( target.parent_path( ), error );
			if ( std::filesystem::file_size( target, error ) == file.m_size && !error ) {
				std::ifstream in( target, std::ios::binary );
				std::vector< char > disk( file.m_size );
				if ( in.read( disk.data( ), static_cast< std::streamsize >( file.m_size ) ) && !std::memcmp( disk.data( ), file.m_data, file.m_size ) )
					continue;
			}
			std::ofstream out( target, std::ios::binary | std::ios::trunc );
			out.write( reinterpret_cast< const char* >( file.m_data ), static_cast< std::streamsize >( file.m_size ) );
			out.close( );
			ok = ok && out.good( );
		}
		s_state = ok ? 1 : -1;
		MESSAGE_INFO( "[vp_impacts] particles vpcf_c -> %s %s", dir.string( ).c_str( ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	int create_effect( const char* vpcf )
	{
		if ( !write_vpcf( ) )
			return -1;
		const int effect = n_materials::particle_create( vpcf );
		static int s_logged = 0;
		if ( s_logged < 6 && ( effect == -1 || s_logged < 3 ) ) {
			++s_logged;
			MESSAGE_INFO( "[vp_impacts] particle %s -> effect %d", vpcf, effect );
		}
		return effect;
	}

	Vector3D color_point( const c_color& color ) { return Vector3D( color[ 0 ], color[ 1 ], color[ 2 ] ); }

	void play_sparks( const Vector3D& position )
	{
		const int effect = create_effect( "particles/botox/vp_sparks.vpcf" );
		n_materials::particle_point( effect, 0, position );
		n_materials::particle_point( effect, 1, color_point( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_spark_color, c_color ) ) );
	}

	/* g_mutex held. velocity flush_buffered_impacts: every impact of the tick moved onto the eye -> last impact ray */
	void flush_impacts( )
	{
		if ( g_buffered.empty( ) )
			return;
		const Vector3D final_pos = g_buffered.back( );
		const Vector3D ray       = final_pos - g_buffered_eye;
		const float ray_len      = ray.Length( );
		if ( ray_len >= 0.1f ) {
			const Vector3D direction = ray * ( 1.f / ray_len );
			const int type           = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int );
			if ( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool ) && type != impact_sparks )
				for ( const Vector3D& impact : g_buffered )
					push_capped( g_boxes, point_t{ g_buffered_eye + direction * ( std::max )( dot( impact - g_buffered_eye, direction ), 0.f ), now( ) }, 64 );
		}
		g_buffered.clear( );
		g_buffered_tick = -1;
	}

	void bullet_impact( void* event )
	{
		const int local_slot = n_materials::local_slot( );
		if ( local_slot < 0 || n_materials::event_int( event, "userid" ) != local_slot )
			return;
		const Vector3D position( n_materials::event_float( event, "x" ), n_materials::event_float( event, "y" ), n_materials::event_float( event, "z" ) );
		if ( !sane( position ) )
			return;

		const float time = now( );
		{
			std::scoped_lock lock( g_mutex );
			push_capped( g_own_impacts, point_t{ position, time }, 64 );

			const int type    = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int );
			const bool effect = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool );
			if ( effect && type != impact_sparks ) {
				const int tick = GlobalVars::GetTickCount( );
				if ( tick != g_buffered_tick ) {
					flush_impacts( );
					g_buffered_tick = tick;
					g_buffered_eye  = eye_of( C_CSPlayerPawn::GetLocalPlayer( ) );
				}
				g_buffered.push_back( position );
			}
		}

		if ( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool ) && GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int ) != impact_overlay )
			play_sparks( position );
	}

	bool any_hurt_feature( )
	{
		return GET_VARIABLE( g_variables.m_vp_impacts_death_sound, bool ) || GET_VARIABLE( g_variables.m_vp_impacts_hit_effect, bool ) ||
		       GET_VARIABLE( g_variables.m_vp_impacts_hit_marker, bool );
	}

	void player_hurt( void* event )
	{
		C_CSPlayerPawn* const local = C_CSPlayerPawn::GetLocalPlayer( );
		if ( !local )
			return;
		C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
		C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
		if ( attacker != reinterpret_cast< C_BaseEntity* >( local ) || !victim || victim == attacker || victim->GetTeamNum( ) == local->GetTeamNum( ) )
			return;

		const int damage   = n_hud::event_int( event, "dmg_health" );
		const int hitgroup = n_hud::event_int( event, "hitgroup" );
		const int health   = n_hud::event_int( event, "health" );
		const bool kill    = health <= 0;
		const float time   = now( );

		static bool logged = false;
		if ( !std::exchange( logged, true ) )
			MESSAGE_INFO( "[vp_impacts] first player_hurt dmg %d hg %d hp %d", damage, hitgroup, health );

		{
			std::scoped_lock lock( g_mutex );
			if ( GET_VARIABLE( g_variables.m_vp_impacts_hit_marker, bool ) ) {
				/* velocity: report-hit contact point, else origin + view offset * 0.75. no report-hit hook:
				   own bullet_impact within 32 u of the hit bone stands in ( bullet_impact can land after player_hurt ) */
				Vector3D position{ };
				bool found = false;
				Vector3D bone{ };
				if ( n_hud::bone_position( victim, n_hud::hitgroup_bone( hitgroup ), bone ) && sane( bone ) ) {
					float best = 32.f;
					for ( const point_t& impact : g_own_impacts ) {
						const float distance = impact.m_position.DistanceTo( bone );
						if ( time - impact.m_time <= 0.5f && time >= impact.m_time && distance < best ) {
							best     = distance;
							position = impact.m_position;
							found    = true;
						}
					}
				}
				if ( !found ) {
					CGameSceneNode* const node = victim->GetSceneNode( );
					const Vector3D* const view = n_hud::field< Vector3D >( victim, "C_BaseModelEntity", "m_vecViewOffset" );
					if ( node && view ) {
						position = node->GetAbsOrigin( ) + *view * 0.75f;
						found    = true;
					}
				}
				if ( found && sane( position ) )
					push_capped( g_markers, point_t{ position, time, damage }, 10 );
			}
		}

		if ( kill && GET_VARIABLE( g_variables.m_vp_impacts_death_sound, bool ) )
			play_death_sound( );
		if ( GET_VARIABLE( g_variables.m_vp_impacts_hit_effect, bool ) )
			g_hit_effect_time = time;
	}

	/* ---- game thread world draws ( RenderStackSystem, like bullets.cpp ) ---- */

	Colors to_colors( const c_color& color, const float alpha = 1.f )
	{
		return Colors( color[ 0 ], color[ 1 ], color[ 2 ], static_cast< int >( color[ 3 ] * std::clamp( alpha, 0.f, 1.f ) ) );
	}

	/* velocity draw_arm: polyline gradient clear -> colour at the middle -> colour */
	void draw_arm( const Vector2D& a, const Vector2D& b, const Colors& color, const float thickness )
	{
		if ( std::hypot( b.x - a.x, b.y - a.y ) < 0.001f )
			return;
		const Vector2D mid( ( a.x + b.x ) * 0.5f, ( a.y + b.y ) * 0.5f );
		RenderStackSystem::Line::Gradient( a, mid, Colors( color.r, color.g, color.b, 0 ), color, thickness );
		RenderStackSystem::Line::Draw( mid, b, color, thickness );
	}

	void draw_markers( const float time )
	{
		const float duration = ( std::max )( GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_duration, float ), 0.01f );
		const int type       = GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_type, int );
		const c_color base   = GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_color, c_color );
		const bool glow      = GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_glow, bool );
		const float strength = GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_glow_strength, float );
		const bool classic   = type == marker_classic || type == marker_both;
		const bool numbers   = type == marker_damage || type == marker_both;
		ImFont* const font   = g_render.m_fonts[ e_font_names::font_name_clarity_inter_medium_15 ];

		for ( auto it = g_markers.begin( ); it != g_markers.end( ); ) {
			const float elapsed = time - it->m_time;
			if ( elapsed > duration || elapsed < 0.f ) {
				it = g_markers.erase( it );
				continue;
			}
			Vector2D screen{ };
			if ( !Math::WorldToScreen( it->m_position, screen ) ) {
				++it;
				continue;
			}
			const float progress = elapsed / duration;
			const int alpha      = static_cast< int >( ( 1.f - progress * progress ) * 255.f );
			const Colors color( base[ 0 ], base[ 1 ], base[ 2 ], alpha );
			const float x = screen.x, y = screen.y;

			float size = 0.f, gap = 0.f;
			if ( classic ) {
				const float expand = 1.f - std::pow( 1.f - ( std::min )( elapsed * 20.f, 1.f ), 4.f );
				const float amount = 6.f * ( 1.f - expand );
				size               = 10.f + amount;
				gap                = 3.f + amount * 0.3f;
			}
			constexpr float k_thickness = 1.25f;

			std::string text{ };
			Vector2D text_pos{ };
			if ( numbers && font ) {
				text            = std::to_string( it->m_damage );
				const ImVec2 sz = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, text.c_str( ) );
				const float shake = ( std::max )( 0.f, 1.f - elapsed * 8.f );
				text_pos = Vector2D( x - sz.x * 0.5f + std::sin( elapsed * 50.f ) * shake * 3.f,
				                     y - ( classic ? 20.f : 0.f ) - sz.y * 0.5f + std::cos( elapsed * 45.f ) * shake * 2.f );
			}

			const auto arms = [ & ]( const Colors& col, const float thickness ) {
				draw_arm( Vector2D( x - size, y - size ), Vector2D( x - gap, y - gap ), col, thickness );
				draw_arm( Vector2D( x + size, y - size ), Vector2D( x + gap, y - gap ), col, thickness );
				draw_arm( Vector2D( x - size, y + size ), Vector2D( x - gap, y + gap ), col, thickness );
				draw_arm( Vector2D( x + size, y + size ), Vector2D( x + gap, y + gap ), col, thickness );
			};

			if ( glow && alpha > 0 ) {
				const int glow_a = static_cast< int >( std::clamp( alpha * strength * 0.3f, 0.f, 255.f ) );
				const Colors glow_col( base[ 0 ], base[ 1 ], base[ 2 ], glow_a );
				if ( classic )
					for ( int t = 0; t < 3; ++t )
						arms( glow_col, k_thickness + 1.f + static_cast< float >( t ) * 2.f );
				static constexpr float k_halo[ 4 ][ 2 ] = { { -1.f, 0.f }, { 1.f, 0.f }, { 0.f, -1.f }, { 0.f, 1.f } };
				if ( !text.empty( ) )
					for ( const auto& d : k_halo )
						RenderStackSystem::Text::Draw( font, Vector2D( text_pos.x + d[ 0 ], text_pos.y + d[ 1 ] ), text.c_str( ), glow_col, false );
			}
			if ( classic )
				arms( color, k_thickness );
			if ( !text.empty( ) )
				RenderStackSystem::Text::Draw( font, text_pos, text.c_str( ), color, false );
			++it;
		}
	}

	void draw_boxes( const float time )
	{
		const float duration = ( std::max )( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_duration, float ), 0.01f );
		const c_color fill   = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_fill_color, c_color );
		const c_color edge   = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_edge_color, c_color );
		const bool glow      = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_glow, bool );
		const float strength = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_glow_strength, float );
		constexpr float k_half = 1.75f;
		static constexpr int k_faces[ 6 ][ 4 ] = { { 0, 3, 2, 1 }, { 4, 5, 6, 7 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 4, 7, 3 }, { 1, 2, 6, 5 } };
		static constexpr int k_edges[ 12 ][ 2 ] = { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
		static constexpr float k_corner[ 8 ][ 3 ] = { { -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 }, { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } };

		for ( auto it = g_boxes.begin( ); it != g_boxes.end( ); ) {
			const float elapsed = time - it->m_time;
			if ( elapsed > duration || elapsed < 0.f ) {
				it = g_boxes.erase( it );
				continue;
			}
			const float progress = elapsed / duration;
			const float fade     = 1.f - progress * progress;
			Vector2D corner[ 8 ]{ };
			bool valid = true;
			for ( int i = 0; i < 8 && valid; ++i )
				valid = Math::WorldToScreen( it->m_position + Vector3D( k_corner[ i ][ 0 ], k_corner[ i ][ 1 ], k_corner[ i ][ 2 ] ) * k_half, corner[ i ] );
			if ( !valid || fade <= 0.f ) {
				++it;
				continue;
			}
			const Colors fill_col = to_colors( fill, fade ), edge_col = to_colors( edge, fade );
			for ( const auto& f : k_faces ) {
				RenderStackSystem::Triangle::Fill( corner[ f[ 0 ] ], corner[ f[ 1 ] ], corner[ f[ 2 ] ], fill_col );
				RenderStackSystem::Triangle::Fill( corner[ f[ 0 ] ], corner[ f[ 2 ] ], corner[ f[ 3 ] ], fill_col );
			}
			if ( glow ) {
				const Colors glow_col( edge_col.r, edge_col.g, edge_col.b, static_cast< int >( std::clamp( edge_col.a * strength * 0.3f, 0.f, 255.f ) ) );
				for ( const auto& e : k_edges ) {
					RenderStackSystem::Line::Draw( corner[ e[ 0 ] ], corner[ e[ 1 ] ], glow_col, 4.f );
					RenderStackSystem::Line::Draw( corner[ e[ 0 ] ], corner[ e[ 1 ] ], glow_col, 2.5f );
				}
			}
			for ( const auto& e : k_edges )
				RenderStackSystem::Line::Draw( corner[ e[ 0 ] ], corner[ e[ 1 ] ], edge_col, 1.f );
			++it;
		}
	}

	/* ---- render thread ---- */

	/* velocity render_hit_effect: 32 bands of edge -> clear gradients on every screen side */
	void render_hit_effect( ImDrawList* list, const float time )
	{
		const float start = g_hit_effect_time.load( );
		if ( !GET_VARIABLE( g_variables.m_vp_impacts_hit_effect, bool ) || start <= 0.f )
			return;
		const float elapsed  = time - start;
		const float duration = ( std::max )( GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_duration, float ), 0.01f );
		if ( elapsed > duration || elapsed < 0.f )
			return;

		const float progress  = elapsed / duration;
		const float fade_in   = 1.f - std::pow( 1.f - ( std::min )( elapsed * 15.f, 1.f ), 3.f );
		const float fade_out  = 1.f - std::pow( progress, 0.6f );
		const float intensity = fade_in * fade_out * ( GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_strength, float ) / 100.f );
		const c_color color   = GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_color, c_color );
		const float sw = static_cast< float >( g_ctx.m_width ), sh = static_cast< float >( g_ctx.m_height );

		constexpr int k_bands = 32;
		for ( int i = 0; i < k_bands; ++i ) {
			const float t       = static_cast< float >( i ) / static_cast< float >( k_bands - 1 );
			const float size    = 0.01f + t * 0.35f;
			const float falloff = std::pow( 1.f - t, 2.5f );
			const int a         = static_cast< int >( ( std::min )( intensity * falloff * 280.f, 255.f ) );
			if ( a <= 0 )
				continue;
			const ImU32 edge  = IM_COL32( color[ 0 ], color[ 1 ], color[ 2 ], a );
			const ImU32 clear = IM_COL32( color[ 0 ], color[ 1 ], color[ 2 ], 0 );
			const float tx = sw * size, ty = sh * size;
			list->AddRectFilledMultiColor( ImVec2( 0.f, 0.f ), ImVec2( tx, sh ), edge, clear, clear, edge );
			list->AddRectFilledMultiColor( ImVec2( sw - tx, 0.f ), ImVec2( sw, sh ), clear, edge, edge, clear );
			list->AddRectFilledMultiColor( ImVec2( 0.f, 0.f ), ImVec2( sw, ty ), edge, edge, clear, clear );
			list->AddRectFilledMultiColor( ImVec2( 0.f, sh - ty ), ImVec2( sw, sh ), clear, clear, edge, edge );
		}
	}

}

void n_vp_impacts::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name )
		return;
	if ( !std::strcmp( name, "bullet_impact" ) ) {
		bullet_impact( event );
		return;
	}
	if ( !std::strcmp( name, "player_hurt" ) && any_hurt_feature( ) )
		player_hurt( event );
}

void n_vp_impacts::on_paint( )
{
	const float time = now( );
	std::scoped_lock lock( g_mutex );
	flush_impacts( );
	if ( !GET_VARIABLE( g_variables.m_vp_impacts_hit_marker, bool ) )
		g_markers.clear( );
	if ( !GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool ) || GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int ) == impact_sparks )
		g_boxes.clear( );
	if ( !ImGui::GetCurrentContext( ) || !C_CSPlayerPawn::GetLocalPlayer( ) )
		return;
	draw_boxes( time );
	draw_markers( time );
}

void n_vp_impacts::render( )
{
	if ( g_ctx.m_unloading || !ImGui::GetCurrentContext( ) )
		return;
	render_hit_effect( ImGui::GetBackgroundDrawList( ), now( ) );
}

void n_vp_impacts::shutdown( ) { PlaySoundW( nullptr, nullptr, 0 ); }

void n_vp_impacts::reset( )
{
	PlaySoundW( nullptr, nullptr, 0 );
	std::scoped_lock lock( g_mutex );
	g_markers.clear( );
	g_boxes.clear( );
	g_own_impacts.clear( );
	g_buffered.clear( );
	g_buffered_tick   = -1;
	g_hit_effect_time = 0.f;
}

/* bullets.cpp tracer style "particle": cp0 start, cp1 end, cp2 rgb, cp3.x lifetime */
void n_vp_impacts::particle_tracer( const Vector3D& from, const Vector3D& to, const c_color& color, const float life )
{
	const int effect = create_effect( "particles/botox/vp_tracer.vpcf" );
	if ( effect == -1 )
		return;
	n_materials::particle_point( effect, 0, from );
	n_materials::particle_point( effect, 1, to );
	n_materials::particle_point( effect, 2, color_point( color ) );
	n_materials::particle_point( effect, 3, Vector3D( life, 0.f, 0.f ) );
}

/* kill_effects.cpp death particles type "fade (mori)": Mori kill_effect fade.vpcf bound to the victim, cp2 rgb */
void n_vp_impacts::death_effect( C_BaseEntity* victim, const c_color& color )
{
	const int effect = create_effect( "particles/botox/vp_fade.vpcf" );
	if ( effect == -1 )
		return;
	n_materials::particle_point( effect, 2, color_point( color ) );
	n_materials::particle_entity( effect, 0, victim );
	n_materials::particle_entity( effect, 1, victim );
}
