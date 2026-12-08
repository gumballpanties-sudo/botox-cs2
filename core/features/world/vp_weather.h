#pragma once
#include <cstdint>

class C_CSPlayerPawn;

namespace n_vp_weather
{
	/* precip types appended after stars ( m_precipitation_type 7.. ) */
	enum e_kind : int { kind_glow_stars = 0, kind_glow_snow, kind_ash, kind_color_snow, kind_wind_rain, kind_color_stars, kind_max };

	/* game thread ( precip_paint ) */
	void frame( int kind, C_CSPlayerPawn* pawn );
	/* precip type clipart: glow stars engine, sprite = clipart shape texture */
	void clipart( C_CSPlayerPawn* pawn );
	void stop( );

	/* client SetShaderParam detour ( map, hash, value ): foliage wind. may swap value to a static vector */
	/* any render worker: true = out ( 4 floats, caller stack ) holds the override */
	bool on_set_shader_param( std::uint32_t hash, float* out );
}
