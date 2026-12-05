#include "../features.h"
#include "fx.h"

#include "../../../valve/structs/c_view_setup.h"

void f_screen::setup( )
{
	n_hud_point::setup( );
	/* heavy shaders compile off thread now, never on the frame a pass turns on */
	n_bloom::preload( );
	n_color_correction::preload( );
	n_screen_blur::preload( );
}

/* unload thread, Present / the hud point can be mid pass: the lock waits it out, g_dead stops the next one */
void f_screen::shutdown( )
{
	std::lock_guard lock( n_fx::g_lock );
	n_fx::g_dead = true;

	n_hud_point::shutdown( );
	n_color_correction::release( );
	n_bloom::release( );
	n_screen_blur::release( );
	n_fx::release( );
}

void f_screen::on_frame_stage( int ) { }

void f_screen::on_override_view( CViewSetup* setup )
{
	if ( !setup )
		return;

	n_fx::mark_in_game( );

	const float origin[ 3 ] = { setup->Origin.x, setup->Origin.y, setup->Origin.z };
	n_hud_point::on_override_view( origin );
}

void f_screen::on_paint( ) { }

/* csgo order ( do_post_screen_space_effects ): bloom, colour last */
void n_fx::run_chain( frame_t& frame )
{
	gpu_mark( "start" );

	n_bloom::run( frame );
	gpu_mark( "bloom" );
	n_color_correction::run( frame );
	gpu_mark( "color" );
}

/* render thread, inside the imgui frame before RenderDrawData. chain here only when the hud point did not record it */
void f_screen::on_render( ImDrawList* )
{
	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) )
		return;

	n_fx::gpu_present( );

	n_hud_point::own_calls( true );
	{
		const n_fx::state_guard_t guard( n_fx::context( ) );

		n_fx::frame_t frame{ };
		const bool have = n_fx::begin_frame( frame );
		n_hud_point::on_present( have ? &frame : nullptr );

		if ( have && n_fx::in_game( ) && !n_hud_point::ran( ) )
			n_fx::run_chain( frame );

		if ( have )
			n_fx::end_frame( frame );
	}
	n_hud_point::own_calls( false );
}

void f_screen::on_create_move( CUserCmd* ) { }
void f_screen::on_event( void*, const char* ) { }
void f_screen::on_level_init( const char* ) { }
void f_screen::on_level_shutdown( ) { }
