#pragma once

/* shot material ( botox csgo shot_chams.h ): frozen copy of the enemy in the pose our shot hit, an own scene object per hit */
namespace n_shot_ghost
{
	void setup( );
	// game thread, once a frame. enemies = live pawn entity indices
	void frame( bool want, float duration, const int* enemies, int count );
	// game thread, frame stage 6: the only place scene objects get made / deleted
	void objects( );
	void on_hurt( void* event );
	// level shutdown ( before the game's ) / unload
	void reset( );

	// render workers: is this one of ours, alpha 0 = draw nothing
	bool find( const void* object, float& alpha );
}
