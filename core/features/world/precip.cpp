#include "world_internal.h"
#include "precip_vpcf.h"
#include "vp_weather.h"
#include "../materials/materials.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

/* rain / ash / storm / snow = cs2's own func_precipitation effects ( scripts/precipitation.vdata -> particles/rain_fx ), spawned
   at the eye and moved with it: they emit in a sphere around the control point, roofs cull them through PRECIPITATIONBLOCKER.
   clipart = glow stars particle with the clipart shape as sprite ( vp_weather.cpp ) */
namespace
{
	enum e_type : int { type_rain = 0, type_ash, type_storm, type_snow, type_clipart, type_embers, type_stars, type_vp_first,
	                   type_max = type_vp_first + n_vp_weather::kind_max };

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

	int g_type = -1;

	void reset( )
	{
		game_stop( );
		n_vp_weather::stop( );
	}
}

void n_world::precip_paint( )
{
	const int type       = GET_VARIABLE( g_variables.m_precipitation_type, int );
	C_CSPlayerPawn* pawn = local_pawn( );
	if ( !GET_VARIABLE( g_variables.m_precipitation, bool ) || !pawn || type < 0 || type >= type_max ) {
		if ( g_type != -1 )
			reset( );
		g_type = -1;
		return;
	}
	if ( type != g_type ) {
		reset( );
		g_type = type;
	}

	if ( type >= type_vp_first )
		n_vp_weather::frame( type - type_vp_first, pawn );
	else if ( type == type_clipart )
		n_vp_weather::clipart( pawn );
	else
		game_frame( type, pawn->GetEyePosition( ), pawn );
}

void n_world::precip_reset( ) { reset( ); }

/* the round restart drops client particles: the next paint creates the effect again */
void n_world::precip_round_start( )
{
	game_stop( );
	n_vp_weather::stop( );
}
