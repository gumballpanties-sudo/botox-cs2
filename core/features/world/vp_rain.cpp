#include "vp_rain.h"
#include "vp_rain_vpcf.h"
#include "vp_sky_lightning.h"
#include "world_internal.h"
#include "../materials/materials.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <vector>

/* amphs weather.cpp ( lightning ), rain_audio.cpp ( thunder ), scene.cpp ( sky flash ) on botox infra */
namespace
{
	constexpr const char* k_lightning_sky    = "particles/embedded/lightning_sky_v4.vpcf";
	constexpr const char* k_lightning_native = "particles/embedded/lightning_native_v3.vpcf";

	/* soundsystem playvol ConCommand callback ( ctx, const CCommand& ): argc +0x438 ( in the pattern ), argv +0x440. 1 hit on the installed build */
	constexpr const char* k_playvol_pattern =
		"4C 8B DC 55 41 55 41 56 41 57 49 8D AB ? ? ? ? 48 81 EC ? ? ? ? 45 33 ED 4C 8B FA BA 01 00 00 00 44 89 6D ? B9 C8 00 00 C0 4C 89 6D ? 89 4D ? 44 8B F2 41 8B 87 38 04 00 00";

	struct snapshot_t {
		std::atomic< bool > m_in_game{ false };
		std::atomic< bool > m_lightning{ false };
		std::atomic< float > m_frequency{ 20.f }, m_intensity{ 1.f };
	};
	snapshot_t g_snap{ };

	/* game thread */
	struct state_t {
		int m_written = 0; // 0 unchecked, 1 ok, -1 failed
		int m_bolt    = -1;
		std::uint64_t m_bolt_event = ~std::uint64_t{ };
		bool m_natural = true;
		Vector3D m_points[ 8 ]{ };
		Vector3D m_center{ };
		bool m_bolt_logged[ 2 ]{ };
	} g{ };

	struct pending_thunder_t {
		double m_at    = 0.0;
		float m_volume = 0.f;
		char m_path[ 80 ]{ };
	};
	std::array< pending_thunder_t, 4 > g_thunder{ };
	void* g_playvol      = nullptr;
	bool g_playvol_tried = false;

	float bounded( const float value, const float fallback, const float low, const float high )
	{
		return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
	}

	bool finite( const Vector3D& v ) { return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z ); }

	double seconds( ) { return n_vp_sky_lightning::seconds_now( ); }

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

	/* children are referenced by their compiled particles/embedded/ path: the loose files keep that folder */
	bool write_files( )
	{
		if ( g.m_written )
			return g.m_written > 0;
		char path[ MAX_PATH ]{ };
		const HMODULE client = GetModuleHandleA( "client.dll" );
		if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) ) {
			g.m_written = -1;
			MESSAGE_INFO( "[vp_rain] client.dll path FAILED, lightning off" );
			return false;
		}
		const std::filesystem::path dir = std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( );
		namespace v = n_vp_rain_vpcf;
		const struct {
			const char* m_name;
			const unsigned char* m_data;
			std::size_t m_size;
		} files[] = { { "particles/embedded/lightning_sky_v4.vpcf_c", v::k_lightning_sky, sizeof( v::k_lightning_sky ) },
			          { "particles/embedded/lightning_native_v3.vpcf_c", v::k_lightning_native, sizeof( v::k_lightning_native ) },
			          { "particles/embedded/lightning_branch0_v3.vpcf_c", v::k_lightning_branch0, sizeof( v::k_lightning_branch0 ) },
			          { "particles/embedded/lightning_branch1_v3.vpcf_c", v::k_lightning_branch1, sizeof( v::k_lightning_branch1 ) },
			          { "particles/embedded/lightning_branch2_v3.vpcf_c", v::k_lightning_branch2, sizeof( v::k_lightning_branch2 ) } };
		bool ok = true;
		for ( const auto& file : files )
			ok = write_file( dir / file.m_name, file.m_data, file.m_size ) && ok;
		g.m_written = ok ? 1 : -1;
		MESSAGE_INFO( "[vp_rain] vpcf_c -> %s %s", dir.string( ).c_str( ), ok ? "ok" : "WRITE FAILED" );
		return ok;
	}

	void destroy( int& effect )
	{
		n_materials::particle_destroy( effect );
		effect = -1;
	}

	void point( const int effect, const int cp, const Vector3D& v ) { n_materials::particle_point( effect, cp, v ); }

	void snapshot( const bool in_game )
	{
		g_snap.m_in_game         = in_game;
		g_snap.m_lightning       = GET_VARIABLE( g_variables.m_vp_rain_lightning, bool );
		g_snap.m_frequency       = n_vp_sky_lightning::frequency_for_interval( GET_VARIABLE( g_variables.m_vp_rain_lightning_interval, float ) );
		g_snap.m_intensity       = GET_VARIABLE( g_variables.m_vp_rain_lightning_intensity, float );
	}

	struct command_t {
		char m_pad[ 0x438 ];
		int m_argc;
		const char** m_argv;
	};
	static_assert( offsetof( command_t, m_argc ) == 0x438 && offsetof( command_t, m_argv ) == 0x440 );

	void seh_playvol( void* fn, command_t* args )
	{
		__try {
			reinterpret_cast< void( __fastcall* )( void*, command_t* ) >( fn )( nullptr, args );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void play_engine_sound( const char* path, const float volume01 )
	{
		if ( !g_playvol_tried ) {
			g_playvol_tried = true;
			g_playvol       = Utils::Memory::SignatureScan( "soundsystem.dll", k_playvol_pattern );
			MESSAGE_INFO( "[vp_rain] thunder: playvol callback %p%s", g_playvol, g_playvol ? "" : " NOT FOUND, thunder off" );
		}
		if ( !g_playvol )
			return;
		char volume[ 16 ];
		std::snprintf( volume, sizeof( volume ), "%.2f", std::clamp( volume01, 0.01f, 1.f ) );
		const char* argv[]{ "playvol", path, volume };
		static command_t args{ };
		args.m_argc = 3;
		args.m_argv = argv;
		seh_playvol( g_playvol, &args );
		args.m_argv = nullptr;
	}

	/* amphs rain_audio on_lightning: close = short delay crack, distant = later rumble ( sound ~1 km in 3 s ) */
	void thunder_after( const std::uint64_t seed, const float volume_percent, const float intensity )
	{
		const float volume = ( std::isfinite( volume_percent ) ? std::clamp( volume_percent, 0.f, 100.f ) / 100.f : 0.8f ) *
		                     std::clamp( std::isfinite( intensity ) ? 0.55f + intensity * 0.3f : 0.85f, 0.4f, 1.f );
		if ( volume <= 0.01f )
			return;
		const bool close       = ( seed & 3 ) == 0;
		const double delay     = close ? 0.25 + ( ( seed >> 8 ) & 255 ) / 255.0 * 0.6 : 1.1 + ( ( seed >> 8 ) & 255 ) / 255.0 * 2.2;
		const unsigned variant = static_cast< unsigned >( ( seed >> 20 ) % ( close ? 4 : 8 ) ) + 1;
		for ( auto& t : g_thunder ) {
			if ( t.m_at != 0.0 )
				continue;
			t.m_at     = seconds( ) + delay;
			t.m_volume = close ? volume : volume * 0.85f;
			std::snprintf( t.m_path, sizeof( t.m_path ), "sounds/ambient/common/thunder/thunder_%s_%02u", close ? "close" : "distant", variant );
			return;
		}
	}

	void tick_thunder( )
	{
		const double now = seconds( );
		for ( auto& t : g_thunder ) {
			if ( t.m_at == 0.0 || now < t.m_at )
				continue;
			/* too late ( alt tab, load ): dropped, not played out of time */
			if ( now - t.m_at < 1.0 )
				play_engine_sound( t.m_path, t.m_volume );
			t = { };
		}
	}

	/* amphs update_lightning: one bolt per strike, natural = engine lightning generator ( cp 0 only ), classic = 8 point v3 bolt */
	void lightning_frame( C_CSPlayerPawn* pawn )
	{
		const float intensity = bounded( GET_VARIABLE( g_variables.m_vp_rain_lightning_intensity, float ), 1.f, 0.f, 3.f );
		if ( !GET_VARIABLE( g_variables.m_vp_rain_lightning, bool ) || intensity <= 0.f ) {
			destroy( g.m_bolt );
			g.m_bolt_event = ~std::uint64_t{ };
			return;
		}
		const double now      = seconds( );
		const float frequency = n_vp_sky_lightning::frequency_for_interval( GET_VARIABLE( g_variables.m_vp_rain_lightning_interval, float ) );
		const auto strike     = n_vp_sky_lightning::event_at( now, frequency );
		if ( strike.age < 0 || strike.age > .70 ) {
			destroy( g.m_bolt );
			return;
		}
		if ( g.m_bolt_event != strike.cycle && strike.age < .30 ) {
			destroy( g.m_bolt );
			g.m_bolt_event        = strike.cycle;
			const Vector3D* view  = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
			const Vector3D camera = pawn->GetEyePosition( );
			if ( !view || !finite( *view ) || !finite( camera ) )
				return;
			const float yaw       = ( view->y + ( static_cast< float >( ( strike.seed >> 24 ) & 255 ) / 255.f - .5f ) * 32.f ) * std::numbers::pi_v< float > / 180.f;
			const float elevation = std::clamp( -view->x + 12.f, 32.f, 70.f ) * std::numbers::pi_v< float > / 180.f;
			constexpr float k_distance = 1000.f;
			const Vector3D center( camera.x + k_distance * std::cos( elevation ) * std::cos( yaw ), camera.y + k_distance * std::cos( elevation ) * std::sin( yaw ),
			                       camera.z + k_distance * std::sin( elevation ) );
			const Vector3D right( -std::sin( yaw ), std::cos( yaw ), 0.f );
			const float slant = ( static_cast< float >( ( strike.seed >> 32 ) & 255 ) / 255.f - .5f ) * 200.f;
			g.m_points[ 0 ]   = Vector3D( center.x - right.x * slant, center.y - right.y * slant, center.z + 280.f );
			g.m_points[ 1 ]   = Vector3D( center.x + right.x * slant, center.y + right.y * slant, center.z - 230.f );
			for ( int branch = 0; branch < 3; ++branch ) {
				const float t          = .24f + branch * .22f;
				const Vector3D& top    = g.m_points[ 0 ];
				const Vector3D& bottom = g.m_points[ 1 ];
				Vector3D& root         = g.m_points[ 2 + branch * 2 ];
				root = Vector3D( top.x + ( bottom.x - top.x ) * t, top.y + ( bottom.y - top.y ) * t, top.z + ( bottom.z - top.z ) * t );
				const float side = ( branch == 1 ? -1.f : 1.f ) * ( 120.f + branch * 30.f );
				g.m_points[ 3 + branch * 2 ] = Vector3D( root.x + right.x * side, root.y + right.y * side, root.z - 110.f - branch * 15.f );
			}
			g.m_center  = center;
			g.m_natural = GET_VARIABLE( g_variables.m_vp_rain_lightning_style, int ) == 0;
			if ( GET_VARIABLE( g_variables.m_vp_rain_thunder_sound, bool ) )
				thunder_after( strike.seed, GET_VARIABLE( g_variables.m_vp_rain_thunder_volume, float ), intensity );
			if ( !write_files( ) )
				return;
			g.m_bolt = n_materials::particle_create( g.m_natural ? k_lightning_sky : k_lightning_native );
			if ( !g.m_bolt_logged[ g.m_natural ] ) {
				g.m_bolt_logged[ g.m_natural ] = true;
				MESSAGE_INFO( "[vp_rain] %s lightning -> effect %d", g.m_natural ? "natural" : "classic", g.m_bolt );
			}
		}
		if ( g.m_bolt == -1 )
			return;
		if ( g.m_natural ) {
			point( g.m_bolt, 0, g.m_center );
			return;
		}
		const float flash = n_vp_sky_lightning::intensity_at( now, true, frequency, intensity );
		const float fade  = static_cast< float >( std::clamp( ( .70 - strike.age ) / .20, 0.0, 1.0 ) );
		for ( int cp = 0; cp < 8; ++cp )
			point( g.m_bolt, cp, g.m_points[ cp ] );
		point( g.m_bolt, 8, Vector3D( ( std::min )( 1.f, intensity * .30f + flash * 1.5f ) * fade, 0.f, 0.f ) );
		point( g.m_bolt, 9, Vector3D( 205.f, 225.f, 255.f ) );
	}

	void stop_particles( )
	{
		destroy( g.m_bolt );
		g.m_bolt_event = ~std::uint64_t{ };
	}
}

void n_vp_rain::on_paint( )
{
	C_CSPlayerPawn* const pawn = n_world::local_pawn( );
	snapshot( pawn != nullptr );
	tick_thunder( );
	droplets_react( );
	if ( !pawn ) {
		stop_particles( );
		return;
	}
	lightning_frame( pawn );
}

void n_vp_rain::on_round_start( ) { stop_particles( ); }

void n_vp_rain::restore( )
{
	stop_particles( );
	g_thunder        = { };
	g_snap.m_in_game = false;
}

void n_vp_rain::shutdown( ) { g_thunder = { }; }

float n_vp_rain::sky_flash( )
{
	if ( !g_snap.m_in_game.load( std::memory_order_relaxed ) )
		return 0.f;
	return n_vp_sky_lightning::current( g_snap.m_lightning.load( std::memory_order_relaxed ), g_snap.m_frequency.load( std::memory_order_relaxed ),
	                                    g_snap.m_intensity.load( std::memory_order_relaxed ) );
}
