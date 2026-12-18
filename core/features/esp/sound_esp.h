#pragma once

/* who made a sound we could hear: "only on sound" esp + sound chams. game thread, index = pawn entity index */
namespace n_sound_esp
{
	void setup( );
	void frame( );
	void reset( );

	// 0 = silent for longer than duration
	float alpha( int index, float duration, bool fade );
	// 1 while "only on sound" is off or the pawn is no enemy, else the sound's alpha
	float player_gate( int index );
}
