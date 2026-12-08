#pragma once
#include "esp.h"
#include "../../cache/cache.h"
#include "../../config/c_color.h"

#include <cstdint>
#include <vector>

class C_BaseEntity;
class C_CSPlayerPawn;

namespace n_esp
{
	// esp.cpp: apply_glow ( kept alive through the DrawGlow hook ), game thread
	void set_glow( C_BaseEntity* entity, bool enable, const c_color& color );
}

/* visual port 12-07 items: mori items ( visible only, render distance, ammo bar / text, pickups ), velocity esp::item groups
   ( overlay / glow / chams ), velocity esp::other bomb panel + lethal warning */
namespace n_vp_items
{
	constexpr int k_groups = 6; // pistol, smg, rifle, shotgun, sniper, utility

	// game thread, f_esp::on_paint before collect_edicts: drops last paint's group glow
	void begin( );
	// game thread, f_esp::on_paint after collect_edicts
	void collect( C_CSPlayerPawn* local, const std::vector< Cache::Entities >& entities, std::vector< n_esp::esp_draw_cmd_t >& out );
	// esp.cpp dropped weapons block: false = visible only / render distance hides it
	bool item_passes( C_CSPlayerPawn* local, C_BaseEntity* item );
	// esp.cpp dropped weapons block, after name / icon. y = first free row under the box
	void draw_ammo( C_BaseEntity* weapon, std::uint16_t def_idx, float l, float t, float r, float b, float y, std::vector< n_esp::esp_draw_cmd_t >& out );

	// render workers ( chams kind_of ): item chams group of this entity index, -1 = none
	int chams_group( int index );
	// game thread ( chams_frame )
	const std::vector< int >& chams_layers( int group, bool occluded );
	const std::vector< c_color >& chams_colors( int group, bool occluded );
}
