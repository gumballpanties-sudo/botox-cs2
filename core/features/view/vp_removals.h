#pragma once
#include "view.h"

class CViewSetup;

/* visual port 12-07 removals ( velocity misc::removals / camera / local_alpha, Mori local visuals ) */
namespace n_vp_removals
{
	void setup( );
	/* game thread, f_view::on_frame_stage */
	void frame_stage( int stage );
	/* game thread, eject: convars + render alpha back */
	void restore( );
	/* game thread, n_world::camera_override_view before f_view aspect */
	void override_fov( CViewSetup* setup, C_CSPlayerPawn* pawn );
	/* any thread ( scene.cpp aggregate draw ): remove world on */
	bool world_removed( );
}
