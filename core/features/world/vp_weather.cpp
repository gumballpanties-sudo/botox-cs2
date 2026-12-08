#include <atomic>
#include "vp_weather.h"
#include "world_internal.h"
#include "precip_vpcf.h"
#include "vp_weather_vpcf.h"
#include "clipart_vpcf.h"
#include "clipart_vtex.h"
#include "../materials/materials.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

/* glow stars / glow snow / ash = 4 effects ( ash: meteor + ash pairs ) 350 u ahead / behind / left / right of the feet, knobs on fixed
   control points. color snow / wind rain / color stars = one effect on the feet, cp 1 = color ( 0..255 ), rain tilts with the wind */
namespace
{
	using namespace n_vp_weather;

	struct file_t {
		const char* m_name;
		const unsigned char* m_data;
		std::size_t m_size;
	};

	constexpr const char* k_glow_stars  = "particles/botox/vp_glow_stars.vpcf";
	constexpr const char* k_glow_snow   = "particles/botox/vp_glow_snow.vpcf";
	constexpr const char* k_ash         = "particles/botox/vp_ash.vpcf";
	constexpr const char* k_meteor      = "particles/botox/vp_meteor.vpcf";
	constexpr const char* k_color_snow  = "particles/botox/vp_color_snow.vpcf";
	constexpr const char* k_wind_rain   = "particles/botox/vp_wind_rain.vpcf";
	constexpr const char* k_color_stars = "particles/botox/vp_color_stars.vpcf";
	constexpr const char* k_names[ kind_max ] = { "glow stars", "glow snow", "ash", "color snow", "wind rain", "color stars" };

	constexpr std::uint32_t k_hash_wind_direction = 0xCDE54581;
	constexpr std::uint32_t k_hash_wind_strength  = 0xEB0D997E;

	struct transform_t {
		float m_px, m_py, m_pz, m_pw;
		float m_qx, m_qy, m_qz, m_qw;
	};
	static_assert( sizeof( transform_t ) == 0x20 );
	/* client 0x180a11c30 ( mgr, effect, cp, const CTransform*, float ); SetControlPoint 0x180a11640 builds { pos, 1.f, quat } and calls it */
	using fn_transform_t = bool( __fastcall* )( void*, int, int, const transform_t*, float );

	constexpr int k_shapes = n_particle_shape::k_last + 1;
	/* g.m_kind key of clipart shape s = k_clipart_key + s */
	constexpr int k_clipart_key = kind_max;

	struct state_t {
		int m_kind = -1;
		std::vector< int > m_effects{ };
		float m_retry = 0.f;
		int m_written = 0; // 0 unchecked, 1 ok, -1 failed
		int m_clipart_written[ k_shapes ]{ };
		bool m_logged[ kind_max + k_shapes ]{ };
		bool m_transform_tried = false;
		fn_transform_t m_transform = nullptr;
	} g{ };

	/* game\csgo\bin\win64\client.dll -> game\csgo, empty = failed */
	std::filesystem::path game_dir( )
	{
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) ) {
			MESSAGE_INFO( "[vp_weather] client.dll path FAILED" );
			return { };
		}
		return std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
	}

	/* same bytes on disk = untouched */
	bool write_file( const std::filesystem::path& target, const unsigned char* data, const std::size_t size )
	{
		std::error_code error;
		std::filesystem::create_directories( target.parent_path( ), error );
		if ( std::filesystem::file_size( target, error ) == size && !error ) {
			std::ifstream in( target, std::ios::binary );
			std::vector< char > disk( size );
			if ( in.read( disk.data( ), static_cast< std::streamsize >( size ) ) && !std::memcmp( disk.data( ), data, size ) )
				return true;
		}
		std::ofstream out( target, std::ios::binary | std::ios::trunc );
		out.write( reinterpret_cast< const char* >( data ), static_cast< std::streamsize >( size ) );
		out.close( );
		return out.good( );
	}

	std::string clipart_vpcf( const int shape )
	{
		char name[ 64 ];
		std::snprintf( name, sizeof( name ), "particles/botox/clipart_shp%02d.vpcf", shape );
		return name;
	}

	/* the shape's sprite texture + its glow stars vpcf copy ( digits + RERL id patched ), once per shape */
	bool write_clipart( const int shape )
	{
		int& written = g.m_clipart_written[ shape ];
		if ( written )
			return written > 0;
		const std::filesystem::path dir = game_dir( );
		const std::vector< unsigned char > texture = n_clipart_vtex::build( shape );
		std::vector< unsigned char > vpcf( std::begin( n_clipart_vpcf::k_vpcf ), std::end( n_clipart_vpcf::k_vpcf ) );
		char digits[ 3 ];
		std::snprintf( digits, sizeof( digits ), "%02d", shape );
		for ( const std::size_t at : n_clipart_vpcf::k_digits )
			std::memcpy( &vpcf[ at ], digits, 2 );
		std::memcpy( &vpcf[ n_clipart_vpcf::k_id_at ], &n_clipart_vpcf::k_ids[ shape ], 8 );

		char vtex[ 64 ];
		std::snprintf( vtex, sizeof( vtex ), "materials/botox/clipart/shp%02d.vtex_c", shape );
		const bool ok = !dir.empty( ) && !texture.empty( ) && write_file( dir / vtex, texture.data( ), texture.size( ) ) &&
		                write_file( dir / ( clipart_vpcf( shape ) + "_c" ), vpcf.data( ), vpcf.size( ) );
		written = ok ? 1 : -1;
		MESSAGE_INFO( "[vp_weather] clipart shape %d vtex %d b + vpcf -> %s", shape, static_cast< int >( texture.size( ) ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	bool write_files( )
	{
		if ( g.m_written )
			return g.m_written > 0;
		const std::filesystem::path dir = game_dir( );
		if ( dir.empty( ) ) {
			g.m_written = -1;
			return false;
		}
		const file_t files[] = { { "particles/botox/vp_glow_stars.vpcf_c", n_vp_weather_vpcf::k_glow_stars, sizeof( n_vp_weather_vpcf::k_glow_stars ) },
			                     { "particles/botox/vp_glow_snow.vpcf_c", n_vp_weather_vpcf::k_glow_snow, sizeof( n_vp_weather_vpcf::k_glow_snow ) },
			                     { "particles/botox/vp_ash.vpcf_c", n_vp_weather_vpcf::k_ash, sizeof( n_vp_weather_vpcf::k_ash ) },
			                     { "particles/botox/vp_meteor.vpcf_c", n_vp_weather_vpcf::k_meteor, sizeof( n_vp_weather_vpcf::k_meteor ) },
			                     { "particles/botox/vp_color_snow.vpcf_c", n_vp_weather_vpcf::k_color_snow, sizeof( n_vp_weather_vpcf::k_color_snow ) },
			                     { "particles/botox/vp_wind_rain.vpcf_c", n_vp_weather_vpcf::k_wind_rain, sizeof( n_vp_weather_vpcf::k_wind_rain ) },
			                     { "particles/botox/vp_color_stars.vpcf_c", n_vp_weather_vpcf::k_color_stars, sizeof( n_vp_weather_vpcf::k_color_stars ) },
			                     /* glow snow samples snow_1.vtex like murky snow ( absent in pak01 ) */
			                     { "materials/particles/environment/snow_1.vtex_c", n_precip_vpcf::k_snow_tex, sizeof( n_precip_vpcf::k_snow_tex ) } };
		bool ok = true;
		for ( const file_t& file : files )
			ok = write_file( dir / file.m_name, file.m_data, file.m_size ) && ok;
		g.m_written = ok ? 1 : -1;
		MESSAGE_INFO( "[vp_weather] vpcf_c -> %s %s", dir.string( ).c_str( ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	bool seh_transform( const fn_transform_t fn, void* manager, const int effect, const transform_t* transform )
	{
		__try {
			return fn( manager, effect, 0, transform, 0.f );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* kind = g.m_kind key ( clipart = k_clipart_key + shape ) */
	void create( const int kind )
	{
		const auto add = [ & ]( const char* vpcf ) { g.m_effects.push_back( n_materials::particle_create( vpcf ) ); };
		const std::string clipart = kind >= k_clipart_key ? clipart_vpcf( kind - k_clipart_key ) : std::string{ };
		switch ( kind ) {
		case kind_glow_stars:
		case kind_glow_snow:
			for ( int i = 0; i < 4; i++ )
				add( kind == kind_glow_stars ? k_glow_stars : k_glow_snow );
			break;
		case kind_ash:
			for ( int i = 0; i < 4; i++ ) {
				add( k_meteor );
				add( k_ash );
			}
			break;
		case kind_color_snow: add( k_color_snow ); break;
		case kind_wind_rain: add( k_wind_rain ); break;
		case kind_color_stars: add( k_color_stars ); break;
		default:
			for ( int i = 0; i < 4 && !clipart.empty( ); i++ )
				add( clipart.c_str( ) );
			break;
		}

		int made = 0;
		for ( const int effect : g.m_effects )
			made += effect != -1;
		if ( !g.m_logged[ kind ] ) {
			g.m_logged[ kind ] = true;
			MESSAGE_INFO( "[vp_weather] %s -> %d / %d effects", kind < kind_max ? k_names[ kind ] : clipart.c_str( ), made, static_cast< int >( g.m_effects.size( ) ) );
		}
		if ( !made )
			g.m_effects.clear( );
	}

	Vector3D color_255( const c_color& c )
	{
		return Vector3D( static_cast< float >( c[ 0 ] ), static_cast< float >( c[ 1 ] ), static_cast< float >( c[ 2 ] ) );
	}

	void point( const int effect, const int cp, const Vector3D& v ) { n_materials::particle_point( effect, cp, v ); }

	/* velocity: wind on = cp 0 transform tilted up to 80 deg along the ( turbulent ) wind heading */
	void rain_origin( const int effect, const Vector3D& origin )
	{
		void* const manager = n_materials::particle_manager( );
		if ( !GET_VARIABLE( g_variables.m_vp_weather_wind, bool ) || !manager ) {
			point( effect, 0, origin );
			return;
		}
		if ( !g.m_transform_tried ) {
			g.m_transform_tried = true;
			g.m_transform       = reinterpret_cast< fn_transform_t >(
                Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 40 48 8B F9 49 8B E9" ) );
			MESSAGE_INFO( "[vp_weather] SetControlPointTransform %p%s", reinterpret_cast< void* >( g.m_transform ), g.m_transform ? "" : " NOT FOUND ( rain not tilted )" );
		}
		if ( !g.m_transform ) {
			point( effect, 0, origin );
			return;
		}

		constexpr float k_rad = std::numbers::pi_v< float > / 180.f;
		const float direction  = GET_VARIABLE( g_variables.m_vp_weather_wind_direction, float ) * k_rad;
		const float strength   = std::clamp( GET_VARIABLE( g_variables.m_vp_weather_wind_strength, float ) / 5.f, 0.f, 1.f );
		const float turbulence = std::clamp( GET_VARIABLE( g_variables.m_vp_weather_wind_turbulence, float ) / 5.f, 0.f, 1.f );
		float vx = strength * std::cos( direction ), vy = strength * std::sin( direction );
		if ( turbulence > 0.f ) {
			const double time   = static_cast< double >( GetTickCount64( ) ) * 0.0006;
			const float noise_x = static_cast< float >( 0.60 * std::sin( time * 0.90 + 0.3 ) + 0.30 * std::sin( time * 2.30 + 1.7 ) + 0.15 * std::sin( time * 5.10 + 4.2 ) );
			const float noise_y = static_cast< float >( 0.60 * std::sin( time * 1.10 + 2.0 ) + 0.30 * std::sin( time * 2.70 + 0.5 ) + 0.15 * std::sin( time * 4.60 + 3.1 ) );
			vx += turbulence * 0.9f * noise_x;
			vy += turbulence * 0.9f * noise_y;
		}
		const float magnitude = ( std::min )( std::sqrt( vx * vx + vy * vy ), 1.f );
		const float tilt      = magnitude * 80.f * k_rad;
		const float heading   = vx != 0.f || vy != 0.f ? std::atan2( vy, vx ) : 0.f;
		const float sine      = std::sin( tilt * 0.5f );
		/* pw = 1 like the game's own SetControlPoint ( velocity wrote 0 ) */
		const transform_t transform{ origin.x, origin.y, origin.z, 1.f, std::sin( heading ) * sine, -std::cos( heading ) * sine, 0.f, std::cos( tilt * 0.5f ) };
		if ( !seh_transform( g.m_transform, manager, effect, &transform ) )
			point( effect, 0, origin );
	}
}

void n_vp_weather::stop( )
{
	for ( const int effect : g.m_effects )
		n_materials::particle_destroy( effect );
	g.m_effects.clear( );
	g.m_kind  = -1;
	g.m_retry = 0.f;
}

namespace
{
	/* glow stars control points: 1 color 0..255, 2 density, 3 intensity, 4 glow intensity, 5 gravity */
	struct stars_t {
		Vector3D m_color, m_density, m_intensity, m_glow, m_gravity;
	};

	stars_t glow_stars( )
	{
		return { color_255( GET_VARIABLE( g_variables.m_vp_weather_stars_color, c_color ) ),
			     Vector3D( GET_VARIABLE( g_variables.m_vp_weather_stars_density, float ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_vp_weather_stars_intensity, float ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_vp_weather_stars_glow_intensity, float ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_vp_weather_stars_gravity_x, float ), GET_VARIABLE( g_variables.m_vp_weather_stars_gravity_y, float ),
			               GET_VARIABLE( g_variables.m_vp_weather_stars_gravity_z, float ) ) };
	}

	/* rainbow = whole system cycles hue ( one color cp, no per particle color ) */
	stars_t clipart_stars( )
	{
		c_color color = GET_VARIABLE( g_variables.m_precipitation_clipart_color, c_color );
		if ( GET_VARIABLE( g_variables.m_precipitation_clipart_color_mode, int ) ) {
			float hue = GET_VARIABLE( g_variables.m_precipitation_clipart_rainbow_speed, float ) * n_world::now( );
			hue -= std::floor( hue );
			color = c_color::from_hsb( hue, std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_saturation, float ), 0.f, 1.f ), 1.f );
		}
		return { color_255( color ), Vector3D( static_cast< float >( std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_density, int ), 100, 1000 ) ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_precipitation_clipart_intensity, float ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_precipitation_clipart_glow_intensity, float ), 0.f, 0.f ),
			     Vector3D( GET_VARIABLE( g_variables.m_precipitation_clipart_gravity_x, float ), GET_VARIABLE( g_variables.m_precipitation_clipart_gravity_y, float ),
			               GET_VARIABLE( g_variables.m_precipitation_clipart_gravity_z, float ) ) };
	}

	void run( int kind, C_CSPlayerPawn* pawn );
}

void n_vp_weather::frame( const int kind, C_CSPlayerPawn* pawn )
{
	if ( kind < 0 || kind >= kind_max || !pawn ) {
		stop( );
		return;
	}
	run( kind, pawn );
}

void n_vp_weather::clipart( C_CSPlayerPawn* pawn )
{
	if ( !pawn ) {
		stop( );
		return;
	}
	run( k_clipart_key + std::clamp( GET_VARIABLE( g_variables.m_precipitation_clipart_shape, int ), 0, k_shapes - 1 ), pawn );
}

namespace
{
void run( const int kind, C_CSPlayerPawn* pawn )
{
	if ( kind != g.m_kind ) {
		n_vp_weather::stop( );
		g.m_kind = kind;
	}

	const float now = n_world::now( );
	if ( g.m_effects.empty( ) ) {
		if ( now < g.m_retry || !( kind >= k_clipart_key ? write_clipart( kind - k_clipart_key ) : write_files( ) ) )
			return;
		g.m_retry = now + 1.f;
		create( kind );
		if ( g.m_effects.empty( ) )
			return;
	}

	CGameSceneNode* const node = pawn->GetSceneNode( );
	if ( !node )
		return;
	const Vector3D origin = node->GetAbsOrigin( );
	if ( origin.x == 0.f && origin.y == 0.f && origin.z == 0.f )
		return;

	if ( kind >= kind_color_snow && kind < kind_max ) {
		const int effect = g.m_effects[ 0 ];
		if ( kind == kind_wind_rain )
			rain_origin( effect, origin );
		else
			point( effect, 0, origin );
		point( effect, 1, color_255( GET_VARIABLE( g_variables.m_vp_weather_color, c_color ) ) );
		return;
	}

	/* mori: dead = effects stay where they are */
	const Vector3D* view = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	if ( !pawn->IsEntityAlive( ) || !view )
		return;
	Vector3D forward{ }, right{ };
	n_world::angle_vectors( *view, &forward, &right, nullptr );
	forward = forward.Normalize( );
	right   = right.Normalize( );
	constexpr float k_distance = 350.f;
	const Vector3D positions[ 4 ] = { origin + forward * k_distance, origin - forward * k_distance, origin + right * k_distance, origin - right * k_distance };

	if ( kind == kind_glow_stars || kind >= k_clipart_key ) {
		const stars_t stars = kind == kind_glow_stars ? glow_stars( ) : clipart_stars( );
		for ( int i = 0; i < 4 && i < static_cast< int >( g.m_effects.size( ) ); i++ ) {
			const int effect = g.m_effects[ i ];
			point( effect, 0, positions[ i ] );
			point( effect, 1, stars.m_color );
			point( effect, 2, stars.m_density );
			point( effect, 3, stars.m_intensity );
			point( effect, 4, stars.m_glow );
			point( effect, 5, stars.m_gravity );
		}
		return;
	}

	if ( kind == kind_glow_snow ) {
		const c_color c = GET_VARIABLE( g_variables.m_vp_weather_snow_color, c_color );
		const Vector3D density( GET_VARIABLE( g_variables.m_vp_weather_snow_density, float ), 0.f, 0.f );
		const Vector3D color( c[ 0 ] / 255.f, c[ 1 ] / 255.f, c[ 2 ] / 255.f );
		const Vector3D size( GET_VARIABLE( g_variables.m_vp_weather_snow_size, float ), 0.f, 0.f );
		const Vector3D glow( GET_VARIABLE( g_variables.m_vp_weather_snow_glow_intensity, float ), 0.f, 0.f );
		const Vector3D gravity( GET_VARIABLE( g_variables.m_vp_weather_snow_gravity_x, float ), GET_VARIABLE( g_variables.m_vp_weather_snow_gravity_y, float ),
		                        GET_VARIABLE( g_variables.m_vp_weather_snow_gravity_z, float ) );
		const Vector3D wind( 0.f, 0.f, 0.f );
		const Vector3D opacity( GET_VARIABLE( g_variables.m_vp_weather_snow_opacity, float ), 0.f, 0.f );
		const Vector3D glow_opacity( GET_VARIABLE( g_variables.m_vp_weather_snow_glow_opacity, float ), 0.f, 0.f );
		for ( int i = 0; i < 4 && i < static_cast< int >( g.m_effects.size( ) ); i++ ) {
			const int effect = g.m_effects[ i ];
			point( effect, 0, positions[ i ] );
			point( effect, 1, density );
			point( effect, 2, color );
			point( effect, 3, size );
			point( effect, 4, glow );
			point( effect, 5, gravity );
			point( effect, 6, wind );
			point( effect, 7, opacity );
			point( effect, 8, glow_opacity );
		}
		return;
	}

	const Vector3D gravity( GET_VARIABLE( g_variables.m_vp_weather_ash_gravity_x, float ), GET_VARIABLE( g_variables.m_vp_weather_ash_gravity_y, float ),
	                        GET_VARIABLE( g_variables.m_vp_weather_ash_gravity_z, float ) );
	const Vector3D color( color_255( GET_VARIABLE( g_variables.m_vp_weather_ash_color, c_color ) ) );
	const Vector3D duration( GET_VARIABLE( g_variables.m_vp_weather_ash_duration, float ), 0.f, 0.f );
	const Vector3D density( GET_VARIABLE( g_variables.m_vp_weather_ash_density, float ), 0.f, 0.f );
	const Vector3D child_density( GET_VARIABLE( g_variables.m_vp_weather_ash_child_density, float ), 0.f, 0.f );
	for ( int i = 0; i < static_cast< int >( g.m_effects.size( ) ); i++ ) {
		const int effect = g.m_effects[ i ];
		point( effect, 0, positions[ i / 2 ] );
		point( effect, 3, gravity );
		point( effect, 4, color );
		point( effect, 5, duration );
		point( effect, 6, density );
		point( effect, 15, child_density );
	}
}
} // namespace

bool n_vp_weather::on_set_shader_param( const std::uint32_t hash, float* out )
{
	if ( hash != k_hash_wind_direction && hash != k_hash_wind_strength )
		return false;
	if ( !GET_VARIABLE( g_variables.m_vp_weather_wind, bool ) )
		return false;
	static std::atomic< bool > s_logged{ false };
	if ( !s_logged.exchange( true ) )
		MESSAGE_INFO( "[vp_weather] foliage wind param %08X first override", hash );
	if ( hash == k_hash_wind_direction ) {
		const float direction = GET_VARIABLE( g_variables.m_vp_weather_wind_direction, float ) * ( std::numbers::pi_v< float > / 180.f );
		out[ 0 ]              = std::cos( direction );
		out[ 1 ]              = std::sin( direction );
		out[ 2 ] = out[ 3 ] = 0.f;
		return true;
	}
	/* foliage packs low / high sway as ( strength, frequency, strength, frequency ) */
	out[ 0 ] = out[ 2 ] = GET_VARIABLE( g_variables.m_vp_weather_wind_strength, float );
	out[ 1 ] = out[ 3 ] = GET_VARIABLE( g_variables.m_vp_weather_wind_turbulence, float );
	return true;
}
