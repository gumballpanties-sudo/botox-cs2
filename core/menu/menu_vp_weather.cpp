#include "menu_internal.h"

namespace
{
	/* precip.cpp type_vp_first: rain ash storm snow clipart embers stars, then these */
	constexpr int k_precip_vp_first = k_precip_clipart + 3;

	void direction( const std::uint32_t x, const std::uint32_t y, const std::uint32_t z, const char* id )
	{
		const std::string tag = std::string( "##" ) + id;
		ImGui::SliderFloat( ( "direction x" + tag ).c_str( ), &GET_VARIABLE( x, float ), -1000.f, 1000.f, "%.0f" );
		ImGui::SliderFloat( ( "direction y" + tag ).c_str( ), &GET_VARIABLE( y, float ), -1000.f, 1000.f, "%.0f" );
		ImGui::SliderFloat( ( "direction z" + tag ).c_str( ), &GET_VARIABLE( z, float ), -1000.f, 1000.f, "%.0f" );
	}
}

/* inside the precipitation popup, after the type combo: knobs of the appended types ( 7 glow stars .. 12 color stars ) */
void menu_vp_weather_precip( )
{
	const int type = GET_VARIABLE( g_variables.m_precipitation_type, int ) - k_precip_vp_first;
	switch ( type ) {
	case 0:
		ImGui::ColorEdit4( "color##vp stars", &GET_VARIABLE( g_variables.m_vp_weather_stars_color, c_color ), color_picker_no_alpha_flags );
		/* labels swapped vs the vars exactly like the donor ui */
		ImGui::SliderFloat( "intensity##vp stars", &GET_VARIABLE( g_variables.m_vp_weather_stars_glow_intensity, float ), 0.f, 5.f, "%.1f" );
		ImGui::SliderFloat( "glow intensity##vp stars", &GET_VARIABLE( g_variables.m_vp_weather_stars_intensity, float ), 0.1f, 5.f, "%.1f" );
		ImGui::SliderFloat( "density##vp stars", &GET_VARIABLE( g_variables.m_vp_weather_stars_density, float ), 100.f, 1000.f, "%.0f" );
		direction( g_variables.m_vp_weather_stars_gravity_x, g_variables.m_vp_weather_stars_gravity_y, g_variables.m_vp_weather_stars_gravity_z, "vp stars" );
		break;
	case 1:
		ImGui::ColorEdit4( "color##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_color, c_color ), color_picker_no_alpha_flags );
		ImGui::SliderFloat( "size##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_size, float ), 0.1f, 1.f, "%.1f" );
		ImGui::SliderFloat( "glow intensity##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_glow_intensity, float ), 0.f, 5.f, "%.1f" );
		ImGui::SliderFloat( "density##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_density, float ), 100.f, 1000.f, "%.0f" );
		ImGui::SliderFloat( "opacity##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_opacity, float ), 0.f, 1.f, "%.2f" );
		ImGui::SliderFloat( "glow opacity##vp snow", &GET_VARIABLE( g_variables.m_vp_weather_snow_glow_opacity, float ), 0.f, 1.f, "%.2f" );
		direction( g_variables.m_vp_weather_snow_gravity_x, g_variables.m_vp_weather_snow_gravity_y, g_variables.m_vp_weather_snow_gravity_z, "vp snow" );
		break;
	case 2:
		ImGui::ColorEdit4( "color##vp ash", &GET_VARIABLE( g_variables.m_vp_weather_ash_color, c_color ), color_picker_no_alpha_flags );
		ImGui::SliderFloat( "duration##vp ash", &GET_VARIABLE( g_variables.m_vp_weather_ash_duration, float ), 1.f, 10.f, "%.1f s" );
		ImGui::SliderFloat( "density##vp ash", &GET_VARIABLE( g_variables.m_vp_weather_ash_density, float ), 100.f, 1000.f, "%.0f" );
		ImGui::SliderFloat( "ash density##vp ash", &GET_VARIABLE( g_variables.m_vp_weather_ash_child_density, float ), 100.f, 1000.f, "%.0f" );
		direction( g_variables.m_vp_weather_ash_gravity_x, g_variables.m_vp_weather_ash_gravity_y, g_variables.m_vp_weather_ash_gravity_z, "vp ash" );
		break;
	case 3:
	case 4:
	case 5: ImGui::ColorEdit4( "color##vp weather", &GET_VARIABLE( g_variables.m_vp_weather_color, c_color ), color_picker_alpha_flags ); break;
	default: break;
	}
}

/* world page "weather" group, own row: foliage sway + wind rain tilt */
void menu_vp_weather( )
{
	ImGui::Checkbox( "wind", &GET_VARIABLE( g_variables.m_vp_weather_wind, bool ) );
	if ( !GET_VARIABLE( g_variables.m_vp_weather_wind, bool ) )
		return;
	ImGui::OptionPopup(
		"wind settings##vp wind",
		[ & ]( ) {
			ImGui::SliderFloat( "strength##vp wind", &GET_VARIABLE( g_variables.m_vp_weather_wind_strength, float ), 0.f, 5.f, "%.1f" );
			ImGui::SliderFloat( "direction##vp wind", &GET_VARIABLE( g_variables.m_vp_weather_wind_direction, float ), 0.f, 360.f, "%.0f" );
			ImGui::SliderFloat( "turbulence##vp wind", &GET_VARIABLE( g_variables.m_vp_weather_wind_turbulence, float ), 0.f, 5.f, "%.1f" );
		},
		ImVec2( 220.f, -1.f ) );
}
