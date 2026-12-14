#pragma once
/* visual port 12-14 unit sky ( amphs live sky + sky chams ): vp_sky.cpp, vp_sky_dome.cpp */
#include <cstdint>

class Vector3D;

namespace n_fx
{
	struct frame_t;
}

namespace n_vp_sky
{
	/* live sky on ( menu, any thread ) */
	bool wanted( );
	/* render thread, f_screen::setup: shader compiles off thread */
	void preload( );
	/* render thread at the hud point ( n_fx lock + state guard held ), before ao. view_proj recorded with this frame, nullptr = live. true = drawn */
	bool run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] );
	/* unload thread under n_fx::g_lock */
	void release( );

	/* game thread ( f_world::on_paint ): map sun direction from C_LightEnvironmentEntity, sky chams dome */
	void on_paint( );
	void on_level_shutdown( );
	/* unload: dome removed ( game thread, f_world::on_frame_stage with m_unloading ) */
	void restore( );

	/* world space direction towards the map sun, false = no light seen in the last 2 s. any thread */
	bool map_sun_dir( float out[ 3 ] );
	/* live orb custom + "move shadows too": light_environment angles ( pitch, yaw, 0 ) the sun should get. game thread */
	bool orb_light_angles( Vector3D& out );

	/* sky chams ( vp_sky_dome.cpp ). render workers: owner entity index of the dome, -1 = none */
	int dome_owner( );
	/* game thread */
	void dome_frame( bool restore );
	void dome_level_shutdown( );
}
