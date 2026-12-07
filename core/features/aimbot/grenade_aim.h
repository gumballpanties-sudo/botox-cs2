#pragma once

class CUserCmd;

// botox csgo hacks\aimbot\grenade_aim.cpp on cs2. game thread only
namespace n_grenade_aim
{
	// before Prediction::Run: latches the weapon state once per cmd ( later CreateMove passes see it mid-tick ), auto throw release
	void latch( CUserCmd* cmd );
	// after Prediction::Run: eye / velocity = post-move ( ThrowGrenade runs after ProcessMovement ); last view writer
	void aim( CUserCmd* cmd );
	void paint( );
	void reset( );
}
