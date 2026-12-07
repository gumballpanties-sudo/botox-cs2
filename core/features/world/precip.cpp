#include "world_internal.h"
#include "precip_vpcf.h"
#include "../../menu/particle_shapes.h"
#include "../materials/materials.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <vector>

/* rain / ash / storm / snow = cs2's own func_precipitation effects ( scripts/precipitation.vdata -> particles/rain_fx ), spawned
   at the eye and moved with it: they emit in a sphere around the control point, roofs cull them through PRECIPITATIONBLOCKER.
   clipart = botox precip_clipart sim: flakes spawn in a cylinder over the eye where the column is open, fall path + landing
   traced once at spawn ( world only mask: never lands on players ). game thread sims + projects in on_paint, render thread
   draws the projected snapshot */
namespace
{
	enum e_type : int { type_rain = 0, type_ash, type_storm, type_snow, type_clipart, type_embers, type_stars, type_max };

	constexpr const char* k_game_effects[ type_max ] = { "particles/rain_fx/rain.vpcf",
		                                                 "particles/rain_fx/ash.vpcf",
		                                                 "particles/rain_fx/rain_storm.vpcf",
		                                                 "particles/botox/falling_snow1.vpcf",
		                                                 nullptr,
		                                                 "particles/botox/falling_ember1.vpcf",
		                                                 "particles/botox/nomove_stars.vpcf" };

	/* stock rain_fx/snow.vpcf never drew ( 12-06 log: created + cp 2 bound, nothing on screen ): snow = murky falling_snow1 */
	bool is_murky( const int type ) { return type == type_snow || type == type_embers || type == type_stars; }

	struct game_precip_t {
		int m_effect = -1, m_type = -1;
		float m_retry = 0.f;
		bool m_logged[ type_max ]{ };
		C_BaseEntity* m_bound = nullptr;
		int m_bind_tries = 0;
		int m_written = 0; // murky vpcf_c on disk: 0 unchecked, 1 ok, -1 failed
	} g_game{ };

	/* loose files under game\csgo load like the custom skybox vtex_c ( Game csgo search path ) */
	bool write_murky_vpcf( )
	{
		if ( g_game.m_written )
			return g_game.m_written > 0;
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) ) {
			g_game.m_written = -1;
			return false;
		}
		/* game\csgo\bin\win64\client.dll -> game\csgo */
		const std::filesystem::path dir = std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
		std::error_code error;
		const struct {
			const char* m_name;
			const unsigned char* m_data;
			std::size_t m_size;
		} files[] = { { "particles/botox/falling_ember1.vpcf_c", n_precip_vpcf::k_embers, sizeof( n_precip_vpcf::k_embers ) },
			          { "particles/botox/nomove_stars.vpcf_c", n_precip_vpcf::k_stars, sizeof( n_precip_vpcf::k_stars ) },
			          { "particles/botox/falling_snow1.vpcf_c", n_precip_vpcf::k_snow, sizeof( n_precip_vpcf::k_snow ) },
			          { "materials/particles/environment/snow_1.vtex_c", n_precip_vpcf::k_snow_tex, sizeof( n_precip_vpcf::k_snow_tex ) } };
		bool ok = true;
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
		g_game.m_written = ok ? 1 : -1;
		MESSAGE_INFO( "[f_world] precipitation murky vpcf_c -> %s %s", dir.string( ).c_str( ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	void game_stop( )
	{
		n_materials::particle_destroy( g_game.m_effect );
		g_game.m_effect     = -1;
		g_game.m_type       = -1;
		g_game.m_bound      = nullptr;
		g_game.m_bind_tries = 0;
	}

	/* CreateEffect can miss while the vpcf is still loading after the precache: retried once a second.
	   rain / ash / snow vpcf carry m_nAllowRenderControlPoint 2 ( storm doesn't, the only one that showed ): they draw only for the
	   player bound to cp 2, so cp 2 = own pawn. the bind fails until the effect's collection exists: tried every frame */
	void game_frame( const int type, const Vector3D& eye, C_CSPlayerPawn* pawn )
	{
		if ( type != g_game.m_type ) {
			game_stop( );
			g_game.m_type  = type;
			g_game.m_retry = 0.f;
		}
		const bool murky = is_murky( type );
		const float now  = n_world::now( );
		if ( g_game.m_effect == -1 && now >= g_game.m_retry && ( !murky || write_murky_vpcf( ) ) ) {
			g_game.m_effect = n_materials::particle_create( k_game_effects[ type ] );
			g_game.m_retry  = now + 1.f;
			if ( !g_game.m_logged[ type ] ) {
				g_game.m_logged[ type ] = true;
				MESSAGE_INFO( "[f_world] precipitation %s -> effect %d", k_game_effects[ type ], g_game.m_effect );
			}
		}
		/* murky: cp 0 = feet, cp 2 = ( density, 0, 0 ) */
		if ( murky ) {
			CGameSceneNode* const node = pawn->GetSceneNode( );
			n_materials::particle_point( g_game.m_effect, 0, node ? node->GetAbsOrigin( ) : eye );
			n_materials::particle_point( g_game.m_effect, 2, Vector3D( std::clamp( GET_VARIABLE( g_variables.m_precipitation_density, float ), 0.f, 200.f ), 0.f, 0.f ) );
			return;
		}
		/* which point the sphere emitter reads is inside the compiled vpcf ( ints, not traced ): both early points sit on the eye */
		n_materials::particle_point( g_game.m_effect, 0, eye );
		n_materials::particle_point( g_game.m_effect, 1, eye );

		auto* const entity = reinterpret_cast< C_BaseEntity* >( pawn );
		if ( g_game.m_effect != -1 && g_game.m_bound != entity ) {
			const bool bound = n_materials::particle_entity( g_game.m_effect, 2, entity );
			if ( bound )
				g_game.m_bound = entity;
			if ( bound || ++g_game.m_bind_tries == 300 )
				MESSAGE_INFO( "[f_world] precipitation cp 2 -> own pawn %s ( %d tries )", bound ? "bound" : "STILL NOT BOUND", g_game.m_bind_tries );
		}
	}
	constexpr float k_top     = 512.f;
	constexpr float k_sky     = 16384.f;
	constexpr float k_depth   = 2048.f;
	constexpr float k_fade_in = 0.4f;
	constexpr float k_settle  = 0.5f;
	constexpr float k_tau     = 6.2831853f;
	constexpr std::uint64_t k_world_mask = CONTENTS_SOLID | CONTENTS_WINDOW | CONTENTS_WORLD_GEOMETRY;

	enum e_kind : int { kind_disc = 0, kind_glow, kind_shape, kind_plane };

	struct flake_t {
		Vector3D m_from{ }, m_vel{ };
		float m_fall = -1.f;
		float m_life = 0.f, m_age = 0.f, m_shown = 0.f;
		float m_size = 1.f, m_spin = 0.f, m_spin_rate = 1.f, m_phase = 0.f, m_hue = 0.f;
		Vector3D m_axis{ 0.f, 0.f, 1.f }, m_u0{ 1.f, 0.f, 0.f }, m_v0{ 0.f, 1.f, 0.f }, m_normal{ 0.f, 0.f, 1.f };
		/* occlusion: eye -> flake world trace every k_vis_period frames, faded so a state flip never pops */
		bool m_seen = false;
		float m_vis = 0.f;
		int m_next_check = 0;
	};

	struct clipart_stats_t {
		float m_up = 0.f, m_gap = 0.f, m_next_log = 0.f;
		int m_behind = 0, m_unseen = 0, m_faded = 0, m_offscreen = 0, m_tiny = 0;
	} g_stats{ };

	constexpr int k_vis_traces = 160;
	constexpr int k_vis_period = 6;
	int g_frame = 0;

	struct draw_t {
		int m_kind, m_shape;
		ImVec2 m_a, m_b, m_u, m_v;
		float m_radius, m_spin;
		ImU32 m_color;
	};

	std::vector< flake_t > g_flakes{ };
	std::minstd_rand g_rng{ 0x5eedu };
	int g_warm = 0, g_fails = 0, g_type = -1;
	bool g_fresh = true;
	float g_last = 0.f;

	std::mutex g_draw_mutex;
	std::vector< draw_t > g_draws{ }, g_build{ };

	float rnd( const float lo, const float hi ) { return std::uniform_real_distribution< float >( lo, hi )( g_rng ); }
	float dot( const Vector3D& a, const Vector3D& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	Vector3D rand_unit( )
	{
		const float z = rnd( -1.f, 1.f ), a = rnd( 0.f, k_tau ), r = std::sqrt( 1.f - z * z );
		return Vector3D( r * std::cos( a ), r * std::sin( a ), z );
	}

	Vector3D area_centre( const Vector3D& eye, const Vector3D& wind, const float speed, const float z )
	{
		const float lead = ( z - eye.z ) / speed;
		return Vector3D( eye.x - wind.x * lead, eye.y - wind.y * lead, z );
	}

	/* 3 of 4 flakes inside the view cone ( yaw +- 75 deg ): the whole visible area gets the density instead of the ground behind */
	bool spawn( flake_t& f, C_CSPlayerPawn* pawn, const Vector3D& eye, const float view_yaw, const float radius, const float speed, const Vector3D& wind,
	            const float ground_time, const bool warm )
	{
		constexpr float k_cone = 75.f * k_tau / 360.f;
		const float angle = rnd( 0.f, 1.f ) < 0.75f ? view_yaw * ( k_tau / 360.f ) + rnd( -k_cone, k_cone ) : rnd( 0.f, k_tau );
		const float dist  = radius * std::sqrt( rnd( 0.f, 1.f ) );
		const Vector3D top = area_centre( eye, wind, speed, eye.z + k_top );
		const Vector3D base( top.x + std::cos( angle ) * dist, top.y + std::sin( angle ) * dist, eye.z );

		/* open column = nothing above, the hit is far up, or the hit is the map's outer shell: cs2 sky brushes never report
		   CONTENTS_SKY, so a sky ceiling a few hundred units up failed every spawn ( 12-05 "clipart doesnt work at all" ).
		   shell test: trace down from above the map; when its first hit ( top face ) sits right over the up hit ( bottom face ),
		   one thin brush is all there is = sky. a roof has the sky shell far above it */
		constexpr float k_open  = 1024.f;
		constexpr float k_shell = 256.f;
		CGameTrace up{ };
		n_world::trace_line( base, base + Vector3D( 0.f, 0.f, k_sky ), pawn, up, k_world_mask | CONTENTS_SKY );
		g_stats.m_up = up.Fraction * k_sky;
		if ( up.AllSolid )
			return false;
		if ( up.Fraction < 1.f && !( up.Contents & CONTENTS_SKY ) && k_sky * up.Fraction < k_open ) {
			const Vector3D top( base.x, base.y, base.z + k_sky );
			CGameTrace down{ };
			n_world::trace_line( top, base, pawn, down, k_world_mask | CONTENTS_SKY );
			const float gap = ( top.z - k_sky * down.Fraction ) - ( base.z + k_sky * up.Fraction );
			g_stats.m_gap   = gap;
			if ( down.AllSolid || gap > k_shell )
				return false;
		}

		const float ceiling = base.z + k_sky * up.Fraction;
		f.m_from = Vector3D( base.x, base.y, ( std::min )( ceiling - 4.f, eye.z + k_top ) );
		f.m_vel  = Vector3D( wind.x, wind.y, -speed * rnd( 0.8f, 1.2f ) );

		const float span = ( f.m_from.z - ( eye.z - k_depth ) ) / -f.m_vel.z;
		CGameTrace down{ };
		n_world::trace_line( f.m_from, f.m_from + f.m_vel * span, pawn, down, k_world_mask | CONTENTS_WATER );

		f.m_fall      = down.Fraction < 1.f && !down.AllSolid ? span * down.Fraction : -1.f;
		f.m_life      = f.m_fall >= 0.f ? f.m_fall + ground_time : span;
		f.m_size      = rnd( 0.75f, 1.25f );
		f.m_spin      = rnd( 0.f, 1.f );
		f.m_spin_rate = rnd( 0.5f, 1.5f ) * ( rnd( 0.f, 1.f ) < 0.5f ? -1.f : 1.f );
		f.m_phase     = rnd( 0.f, k_tau );
		f.m_hue       = rnd( 0.f, 1.f );
		f.m_normal    = f.m_fall >= 0.f && down.Normal.Length( ) > 0.5f ? down.Normal : Vector3D( 0.f, 0.f, 1.f );
		f.m_axis      = rand_unit( );
		f.m_u0        = rand_unit( );
		for ( int tries = 0; tries < 8; tries++ ) {
			const Vector3D r = rand_unit( );
			f.m_v0           = r - f.m_u0 * dot( f.m_u0, r );
			if ( f.m_v0.Length( ) > 0.1f )
				break;
		}
		f.m_v0    = f.m_v0.Normalize( );
		f.m_age        = warm ? rnd( 0.f, f.m_life ) : 0.f;
		f.m_shown      = 0.f;
		f.m_next_check = 0;
		return true;
	}

	ImVec2 to_im( const Vector2D& v ) { return ImVec2( v.x, v.y ); }

	void reset( )
	{
		game_stop( );
		g_flakes.clear( );
		g_warm  = 0;
		g_fresh = true;
		g_fails = 0;
		std::lock_guard lock( g_draw_mutex );
		g_draws.clear( );
	}
}

void n_world::precip_paint( )
{
	const int type       = GET_VARIABLE( g_variables.m_precipitation_type, int );
	C_CSPlayerPawn* pawn = local_pawn( );
	if ( !GET_VARIABLE( g_variables.m_precipitation, bool ) || !pawn || !Interfaces::pCSGOInput || !ImGui::GetCurrentContext( ) || type < 0 ||
	     type >= type_max ) {
		if ( !g_flakes.empty( ) || g_type != -1 )
			reset( );
		g_type = -1;
		return;
	}
	if ( type != g_type ) {
		reset( );
		g_type = type;
	}

	if ( type != type_clipart ) {
		game_frame( type, pawn->GetEyePosition( ), pawn );
		return;
	}

	const Vector3D* view = Interfaces::pCSGOInput->GetViewAngles( );
	if ( !view )
		return;

	const float now = n_world::now( );
	const float dt  = std::clamp( now - g_last, 0.f, 0.1f );
	g_last          = now;

	const int target          = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_density, int ), 10, 6000 );
	const float radius        = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_radius, float ), 100.f, 8000.f );
	const float size          = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_size, float ), 0.1f, 32.f );
	const float spin          = GET_VARIABLE( g_variables.m_precipitation_clipart_spin, float );
	const float sway          = GET_VARIABLE( g_variables.m_precipitation_clipart_sway, float );
	const int shape           = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_shape, int ), 0, n_particle_shape::k_last );
	const int color_mode      = GET_VARIABLE( g_variables.m_precipitation_clipart_color_mode, int );
	const int glow_mode       = GET_VARIABLE( g_variables.m_precipitation_clipart_glow, int );
	const c_color picked      = GET_VARIABLE( g_variables.m_precipitation_clipart_color, c_color );
	const c_color glow_color  = GET_VARIABLE( g_variables.m_precipitation_clipart_glow_color, c_color );
	const float saturation    = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_saturation, float ), 0.f, 1.f );
	const float hue_shift     = color_mode == 2 ? GET_VARIABLE( g_variables.m_precipitation_clipart_rainbow_speed, float ) * now : 0.f;
	const float lift          = shape ? n_particle_shape::k_scale : 1.f;
	const bool planar         = GET_VARIABLE( g_variables.m_precipitation_clipart_3d, bool );
	const float wind_speed    = GET_VARIABLE( g_variables.m_precipitation_clipart_wind, float );
	const float wind_yaw      = GET_VARIABLE( g_variables.m_precipitation_clipart_wind_yaw, float ) * ( k_tau / 360.f );
	const Vector3D wind( std::cos( wind_yaw ) * wind_speed, std::sin( wind_yaw ) * wind_speed, 0.f );
	const float speed       = std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_speed, float ), 1.f, 2000.f );
	const float ground_time = ( std::max )( GET_VARIABLE( g_variables.m_precipitation_clipart_ground_time, float ), 0.f );

	const Vector3D eye = pawn->GetEyePosition( );
	Vector3D fwd{ }, right{ };
	angle_vectors( *view, &fwd, &right, nullptr );

	if ( g_fresh ) {
		g_warm  = target * 3;
		g_fresh = false;
	}

	g_build.clear( );
	const auto screen_radius = [ & ]( const Vector3D& at, const Vector2D& centre, const float s ) {
		Vector2D edge{ };
		return Math::WorldToScreen( at + right * s, edge ) ? ( edge - centre ).Length( ) : 0.f;
	};

	std::size_t live = 0;
	int traces       = 0;
	g_frame++;
	for ( flake_t& f : g_flakes ) {
		f.m_age += dt;
		f.m_shown += dt;
		if ( f.m_age >= f.m_life )
			continue;

		const bool landed  = f.m_fall >= 0.f && f.m_age >= f.m_fall;
		const float t      = landed ? f.m_fall : f.m_age;
		const float s      = f.m_size * size;
		const float settle = f.m_fall >= 0.f ? std::clamp( ( f.m_fall - t ) / k_settle, 0.f, 1.f ) : 1.f;
		const float wobble = sway * settle;
		Vector3D at( f.m_from.x + f.m_vel.x * t + std::sin( t * 1.7f + f.m_phase ) * wobble,
		             f.m_from.y + f.m_vel.y * t + std::cos( t * 1.1f + f.m_phase * 1.7f ) * wobble, f.m_from.z + f.m_vel.z * t );
		if ( planar )
			at = at + f.m_normal * ( 0.3f + s * lift * settle );
		else
			at.z += s * lift;

		const Vector3D centre = area_centre( eye, wind, speed, at.z );
		const float dx = at.x - centre.x, dy = at.y - centre.y;
		const float dist = std::sqrt( dx * dx + dy * dy );
		if ( dist > radius ) {
			g_warm += 3;
			continue;
		}
		flake_t& kept = g_flakes[ live++ ];
		kept          = f;

		const Vector3D rel = at - eye;
		if ( dot( rel, fwd ) < -0.5f * rel.Length( ) - s * 2.8f ) {
			g_stats.m_behind++;
			continue;
		}

		/* ponytail: fixed trace budget a frame, so huge densities re-check slower ( stale up to density / budget frames ) */
		if ( kept.m_next_check <= g_frame && traces < k_vis_traces ) {
			traces++;
			CGameTrace sight{ };
			n_world::trace_line( eye, at, pawn, sight, k_world_mask );
			const float length = rel.Length( );
			kept.m_seen       = sight.Fraction >= 1.f || ( 1.f - sight.Fraction ) * length < 12.f + s;
			kept.m_next_check = g_frame + k_vis_period + static_cast< int >( g_rng( ) % k_vis_period );
		}
		kept.m_vis = std::clamp( kept.m_vis + ( kept.m_seen ? dt : -dt ) * 8.f, 0.f, 1.f );

		float alpha = kept.m_vis * ( std::min )( f.m_shown / k_fade_in, 1.f ) * std::clamp( ( radius - dist ) / ( radius * 0.15f ), 0.f, 1.f );
		if ( landed )
			alpha *= f.m_life > f.m_fall ? 1.f - ( f.m_age - f.m_fall ) / ( f.m_life - f.m_fall ) : 0.f;
		if ( alpha <= 0.01f ) {
			( kept.m_vis <= 0.f ? g_stats.m_unseen : g_stats.m_faded )++;
			continue;
		}

		c_color color = picked;
		if ( color_mode ) {
			float hue = f.m_hue * ( color_mode == 2 ? 0.15f : 1.f ) + hue_shift;
			hue -= std::floor( hue );
			color = c_color::from_hsb( hue, saturation, 1.f, picked.base< color_type_a >( ) );
		}

		Vector2D c{ };
		if ( !Math::WorldToScreen( at, c ) ) {
			g_stats.m_offscreen++;
			continue;
		}

		const float r = screen_radius( at, c, s );
		if ( r < 0.2f ) {
			g_stats.m_tiny++;
			continue;
		}

		const c_color* glow = glow_mode == 1 ? &color : glow_mode == 2 ? &glow_color : nullptr;
		if ( glow )
			g_build.push_back( { kind_glow, 0, to_im( c ), { }, { }, { }, r * 2.8f, 0.f, glow->get_u32( alpha * 0.5f ) } );

		if ( planar ) {
			const float angle = ( f.m_spin + f.m_spin_rate * spin * t ) * k_tau, land = ( f.m_spin + f.m_spin_rate * spin * f.m_fall ) * k_tau;
			Vector3D u{ }, v{ };
			n_particle_shape::tumble_frame( &f.m_axis.x, &f.m_u0.x, &f.m_v0.x, angle, land, &f.m_normal.x, settle, &u.x, &v.x );
			const float rs = shape ? s * n_particle_shape::k_scale : s;
			Vector2D pu{ }, pv{ };
			if ( Math::WorldToScreen( at + u * rs, pu ) && Math::WorldToScreen( at + v * rs, pv ) )
				g_build.push_back( { kind_plane, shape, to_im( c ), { }, to_im( pu - c ), to_im( pv - c ), 0.f, 0.f, color.get_u32( alpha ) } );
			continue;
		}

		float spin_at = f.m_spin + f.m_spin_rate * spin * t;
		spin_at -= std::floor( spin_at );
		if ( !shape )
			g_build.push_back( { kind_disc, 0, to_im( c ), { }, { }, { }, r, 0.f, color.get_u32( alpha ) } );
		else
			g_build.push_back( { kind_shape, shape, to_im( c ), { }, { }, { }, r * n_particle_shape::k_scale, spin_at, color.get_u32( alpha ) } );
	}
	g_flakes.resize( live );
	g_warm = ( std::min )( g_warm, target * 3 );

	/* ponytail: fixed attempt cap; 256 misses in a row ( indoors ) = 4 a frame until one lands */
	int attempts = ( std::min )( target - static_cast< int >( g_flakes.size( ) ), g_warm > 0 ? 128 : 48 );
	if ( g_fails >= 256 )
		attempts = ( std::min )( attempts, 4 );
	for ( int i = 0; i < attempts; i++ ) {
		const bool warm = g_warm > 0;
		if ( warm )
			--g_warm;
		flake_t f{ };
		if ( spawn( f, pawn, eye, view->y, radius, speed, wind, ground_time, warm ) ) {
			g_flakes.push_back( f );
			g_fails = 0;
		} else
			g_fails = ( std::min )( g_fails + 1, 1 << 20 );
	}

	if ( now >= g_stats.m_next_log ) {
		g_stats.m_next_log = now + 5.f;
		MESSAGE_INFO( "[f_world] clipart flakes %d / %d, draws %d, fails %d, last up %.0f gap %.0f | 5 s drops: behind %d unseen %d faded %d offscreen %d tiny %d",
		              static_cast< int >( g_flakes.size( ) ), target, static_cast< int >( g_build.size( ) ), g_fails, g_stats.m_up, g_stats.m_gap, g_stats.m_behind,
		              g_stats.m_unseen, g_stats.m_faded, g_stats.m_offscreen, g_stats.m_tiny );
		g_stats.m_behind = g_stats.m_unseen = g_stats.m_faded = g_stats.m_offscreen = g_stats.m_tiny = 0;
	}

	std::lock_guard lock( g_draw_mutex );
	g_draws.swap( g_build );
}

void n_world::precip_render( ImDrawList* list )
{
	std::lock_guard lock( g_draw_mutex );
	for ( const draw_t& d : g_draws ) {
		switch ( d.m_kind ) {
		case kind_disc: list->AddCircleFilled( d.m_a, d.m_radius, d.m_color, 12 ); break;
		case kind_glow: {
			const ImU32 a = ( d.m_color >> IM_COL32_A_SHIFT ) & 0xFF;
			for ( int i = 3; i >= 1; i-- )
				list->AddCircleFilled( d.m_a, d.m_radius * i / 3.f, ( d.m_color & ~IM_COL32_A_MASK ) | ( ( a / 3 ) << IM_COL32_A_SHIFT ), 16 );
			break;
		}
		case kind_shape: n_particle_shape::fill( list, d.m_a, d.m_radius, d.m_spin, d.m_color, d.m_shape ); break;
		case kind_plane: {
			const auto map = [ & ]( const float x, const float y ) {
				return ImVec2( d.m_a.x + d.m_u.x * x + d.m_v.x * y, d.m_a.y + d.m_u.y * x + d.m_v.y * y );
			};
			ImVec2 pts[ n_particle_shape::k_max_points ];
			if ( !d.m_shape ) {
				constexpr int k_segments = 16;
				for ( int i = 0; i < k_segments; i++ )
					pts[ i ] = map( std::cos( i * k_tau / k_segments ), std::sin( i * k_tau / k_segments ) );
				list->AddConvexPolyFilled( pts, k_segments, d.m_color );
				break;
			}
			float unit[ n_particle_shape::k_max_points ][ 2 ];
			const int n = n_particle_shape::outline( d.m_shape, unit );
			for ( int i = 0; i < n; i++ )
				pts[ i ] = map( unit[ i ][ 0 ], unit[ i ][ 1 ] );
			n_particle_shape::fill_screen( list, d.m_a, pts, n, d.m_color, d.m_shape );
			break;
		}
		}
	}
}

void n_world::precip_reset( ) { reset( ); }

/* the round restart drops client particles: the next paint creates the effect again */
void n_world::precip_round_start( ) { game_stop( ); }
