#pragma once

#include "esp.h"

class CUserCmd;

// visual port 12-07 unit grenade: Mori smoke / molotov radius, velocity inferno overlay + landing indicators, thrown projectile filter,
// velocity straight throw. Draw = game thread ( f_esp::on_paint via collect_grenades ); cmd = game thread CreateMove
namespace n_vp_grenade
{
	void collect( std::vector< n_esp::esp_draw_cmd_t >& out );
	void reset( );

	// render thread, smoke volume draw hook: true = every live smoke volume has a fresh wireframe drawn, skip the fog
	bool replace_smoke( );

	// esp.cpp thrown projectiles: per type toggle + max distance ( m )
	bool thrown_allowed( const char* cls, const Vector3D& pos );

	// before Prediction::Run: latch weapon state once per cmd
	void on_create_move_pre( CUserCmd* cmd );
	// after Prediction::Run, before n_grenade_aim::aim ( grenade aim keeps the last word )
	void on_create_move_post( CUserCmd* cmd );

	/* shared with esp_grenades.cpp: velocity projectile overlay indicator */
	struct indicator_style_t {
		std::uint32_t arc = 0, icon = 0, background = 0;
		bool glow         = false;
		float glow_strength = 1.f;
	};
	bool project_full( const Vector3D& world, ImVec2& screen, float& w, bool& on_screen );
	// on screen = at screen, off screen = clamped to the edge with an arrow
	void push_landing_indicator( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& world, float timer_frac, bool is_fire, const indicator_style_t& style );
	void push_indicator( std::vector< n_esp::esp_draw_cmd_t >& out, float cx, float cy, float dir_angle, bool has_arrow, float timer_frac, float alpha, bool is_fire,
	                     const indicator_style_t& style );
}
