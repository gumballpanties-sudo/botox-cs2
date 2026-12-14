#include "menu_internal.h"

/* visual port 12-14 unit rain rows ( amphs menu.world.cpp weather column ), visuals > world "weather" group, after precipitation */
void menu_vp_rain_lightning( )
{
	ImGui::Checkbox( "lightning", &GET_VARIABLE( g_variables.m_vp_rain_lightning, bool ) );
	if ( !GET_VARIABLE( g_variables.m_vp_rain_lightning, bool ) )
		return;
	ImGui::OptionPopup(
		"lightning settings",
		[ & ]( ) {
			int& style = GET_VARIABLE( g_variables.m_vp_rain_lightning_style, int );
			style      = std::clamp( style, 0, 1 );
			ImGui::Combo( "style##lightning", &style, "natural (storm)\0classic\0" );
			ImGui::SliderFloat( "interval##lightning", &GET_VARIABLE( g_variables.m_vp_rain_lightning_interval, float ), 1.f, 15.f, "%.1f s" );
			ImGui::SliderFloat( "intensity##lightning", &GET_VARIABLE( g_variables.m_vp_rain_lightning_intensity, float ), 0.f, 3.f, "%.2fx" );
			ImGui::Checkbox( "thunder sound##lightning", &GET_VARIABLE( g_variables.m_vp_rain_thunder_sound, bool ) );
			ImGui::SliderFloat( "volume##thunder", &GET_VARIABLE( g_variables.m_vp_rain_thunder_volume, float ), 0.f, 100.f, "%.0f%%" );
		},
		ImVec2( 220.f, -1.f ) );
}

void menu_vp_rain_droplets( )
{
	ImGui::Checkbox( "rain droplets", &GET_VARIABLE( g_variables.m_vp_rain_droplets, bool ) );
	if ( !GET_VARIABLE( g_variables.m_vp_rain_droplets, bool ) )
		return;
	ImGui::OptionPopup(
		"rain droplets settings",
		[ & ]( ) {
			ImGui::SliderFloat( "intensity##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_intensity, float ), 0.f, 2.f, "%.2f" );
			ImGui::SliderFloat( "density##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_density, float ), 0.25f, 3.f, "%.2f" );
			ImGui::SliderFloat( "speed##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_speed, float ), 0.f, 2.f, "%.2f" );
			ImGui::SliderFloat( "size##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_size, float ), 0.25f, 2.f, "%.2f" );
			ImGui::SliderFloat( "fog##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_fog, float ), 0.f, 1.f, "%.2f" );
			ImGui::SliderFloat( "react##rain", &GET_VARIABLE( g_variables.m_vp_rain_droplets_react, float ), 0.f, 2.f, "%.2f" );
		},
		ImVec2( 220.f, -1.f ) );
}
