#pragma once

/* velocity port 12-07: hat, scope overlay, scoreboard weapons, reveal radar */
namespace n_vp_hud
{
	/* game thread, f_hud::on_frame_stage ( before original FSN ) */
	void on_frame_stage( int stage );
	/* game thread, f_hud::on_paint */
	void on_paint( );
	/* render thread, f_hud::on_render */
	void on_render( );
}
