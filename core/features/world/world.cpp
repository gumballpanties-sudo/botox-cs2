#include "world_internal.h"
#include "../../menu/menu.h"
#include "map_geo/view.h"
#include "vp_surface.h"
#include "vp_sky.h"
#include "vp_lights.h"
#include "vp_rain.h"
#include "vp_grenadefx.h"
#include "../hud/vp_impacts.h"

#include <chrono>
#include <cmath>
#include <thread>
#include <unordered_map>

namespace n_ambient_occlusion { void update( bool restore_only ); } // screen/ambient_occlusion.cpp

float n_world::now( )
{
	static const auto start = std::chrono::steady_clock::now( );
	return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
}

/* botox check_input: 0 always ( off while the menu is open ), 1 hold, 2 toggle on release */
bool n_world::bind_active( const key_bind_t& bind )
{
	DWORD process = 0;
	GetWindowThreadProcessId( GetForegroundWindow( ), &process );
	const bool focused = process == GetCurrentProcessId( );
	const bool blocked = g_menu.m_opened || !focused;
	const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

	switch ( bind.m_key_style ) {
	case 0: return !g_menu.m_opened;
	case 1: return down( bind.m_key ) && !blocked;
	case 2: {
		/* ponytail: polled edge, a press + release between two calls is missed */
		static std::unordered_map< const key_bind_t*, std::pair< bool, bool > > s_state;
		auto& [ was_down, on ] = s_state[ &bind ];
		const bool is_down     = down( bind.m_key );
		if ( was_down && !is_down && !blocked )
			on = !on;
		was_down = is_down;
		return on;
	}
	default: return false;
	}
}

C_CSPlayerPawn* n_world::local_pawn( )
{
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return nullptr;
	return C_CSPlayerPawn::GetLocalPlayer( );
}

bool n_world::scoped( C_CSPlayerPawn* pawn )
{
	static const std::uint32_t offset = SchemaManager::GetOffset( "C_CSPlayerPawn", "m_bIsScoped" );
	return pawn && offset && *reinterpret_cast< bool* >( reinterpret_cast< std::uintptr_t >( pawn ) + offset );
}

bool n_world::trace_line( const Vector3D& from, const Vector3D& to, C_CSPlayerPawn* skip, CGameTrace& out, const std::uint64_t mask )
{
	CRay ray{ };
	CTraceFilter filter{ skip, mask, 3, 15 };
	out = { };
	__try {
		return TraceManager::TraceShape( from, to, &ray, &filter, &out );
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		out.Fraction = 1.f;
		return false;
	}
}

void n_world::angle_vectors( const Vector3D& angles, Vector3D* forward, Vector3D* right, Vector3D* up )
{
	constexpr float k_rad = 3.14159265358979323846f / 180.f;
	const float sp = std::sin( angles.x * k_rad ), cp = std::cos( angles.x * k_rad );
	const float sy = std::sin( angles.y * k_rad ), cy = std::cos( angles.y * k_rad );
	const float sr = std::sin( angles.z * k_rad ), cr = std::cos( angles.z * k_rad );

	if ( forward )
		*forward = Vector3D( cp * cy, cp * sy, -sp );
	if ( right )
		*right = Vector3D( -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp );
	if ( up )
		*up = Vector3D( cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp );
}

void f_world::setup( )
{
	n_world::scoped( nullptr );
	n_world::camera_setup( );
	n_world::scene_setup( );
	n_vp_surface::setup( );
	n_vp_grenadefx::setup( );
	n_vp_world::setup( );
}

/* unload thread: game state is put back by the game thread ( on_frame_stage sees m_unloading ), wait for it */
void f_world::shutdown( )
{
	for ( int i = 0; i < 30 && !n_world::g_restored.load( ); i++ )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	n_world::camera_restore( );
	n_vp_mapgeo::shutdown( );
	n_vp_surface::shutdown( );
	n_vp_grenadefx::shutdown( );
	n_vp_impacts::shutdown( );
	n_vp_rain::shutdown( );
}

void f_world::on_frame_stage( const int stage )
{
	n_vp_surface::on_frame_stage( stage );
	n_vp_lights::on_frame_stage( stage );
	n_vp_grenadefx::on_frame_stage( stage );
	if ( g_ctx.m_unloading ) {
		n_world::fog_update( true );
		n_world::sun_update( true );
		n_world::dof_update( true );
		n_ambient_occlusion::update( true );
		n_world::precip_reset( );
		n_vp_rain::restore( );
		n_world::camera_restore( );
		n_vp_world::restore( );
		n_vp_sky::restore( );
		n_world::g_restored = true;
		return;
	}

	n_world::camera_snapshot( );
	n_world::scene_snapshot( );
	n_vp_world::snapshot( );

	if ( stage == 7 )
		n_world::fog_update( false );
}

void f_world::on_override_view( CViewSetup* setup )
{
	if ( !g_ctx.m_unloading )
		n_world::camera_override_view( setup );
}

void f_world::on_paint( )
{
	n_vp_mapgeo::on_paint( );
	if ( g_ctx.m_unloading )
		return;
	n_world::sun_update( false );
	n_vp_sky::on_paint( );
	n_world::dof_update( false );
	n_ambient_occlusion::update( false );
	n_world::bullets_frame( );
	n_world::bullets_paint( );
	n_world::precip_paint( );
	n_vp_rain::on_paint( );
}

void f_world::on_render( ImDrawList* list )
{
	if ( list )
		n_vp_mapgeo::on_render( list );
}
void f_world::on_create_move( CUserCmd* ) { }

void f_world::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name )
		return;
	n_world::bullets_event( event, name );
	if ( !std::strcmp( name, "round_start" ) ) {
		n_world::precip_round_start( );
		n_vp_rain::on_round_start( );
	}
}

void f_world::on_level_init( const char* map ) { n_world::bullets_reset( ); n_vp_mapgeo::on_level_init( map ); n_vp_surface::on_level_init( map ); n_vp_lights::on_level_init( map ); }

void f_world::on_level_shutdown( )
{
	n_world::fog_level_shutdown( );
	n_world::sun_level_shutdown( );
	n_world::scene_level_shutdown( );
	n_vp_world::level_shutdown( );
	n_vp_sky::on_level_shutdown( );
	n_world::precip_reset( );
	n_vp_rain::restore( );
	n_world::bullets_reset( );
	n_vp_mapgeo::on_level_shutdown( );
	n_vp_surface::on_level_shutdown( );
	n_vp_lights::on_level_shutdown( );
	n_vp_grenadefx::on_level_shutdown( );
}
