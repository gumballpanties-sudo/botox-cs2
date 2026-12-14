#pragma once
#include <cstdint>

namespace n_fx { struct frame_t; }

/* visual port 12-14 unit rain ( amphs weather.cpp lightning + thunder / postfx rain droplets / scene sky flash ) */
namespace n_vp_rain
{
	/* game thread, f_world::on_paint after precip_paint: lightning, thunder, droplets react */
	void on_paint( );
	/* f_world::on_event round_start: the restart drops client particles */
	void on_round_start( );
	/* game thread: f_world::on_frame_stage unloading branch + f_world::on_level_shutdown */
	void restore( );
	/* unload thread, f_world::shutdown */
	void shutdown( );

	/* any thread ( scene.cpp DrawSkyboxArray ): lightning flash 0..~4, 0 = no strike lit now */
	float sky_flash( );

	/* rain droplets lens pass ( vp_rain_droplets.cpp ) */
	void droplets_preload( );
	bool droplets_wanted( );
	/* render thread at the hud point, lock held. true = drawn */
	bool droplets_run( n_fx::frame_t& frame );
	void droplets_release( );
	/* game thread ( on_paint ): jump / fall / landing / flick targets */
	void droplets_react( );
}
