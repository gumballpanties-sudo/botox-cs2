#include "menu_internal.h"

/* visual port 12-14 unit lights ( amphs menu.world.cpp dynamic light rows ) */
void menu_vp_lights_dlight( )
{
	ImGui::Checkbox( "dynamic light", &GET_VARIABLE( g_variables.m_dlight, bool ) );
	if ( GET_VARIABLE( g_variables.m_dlight, bool ) ) {
		ImGui::OptionPopup(
			"dynamic light settings",
			[ & ]( ) {
				ImGui::Checkbox( "local##dl_self", &GET_VARIABLE( g_variables.m_dlight_local, bool ) );
				ImGui::ColorEdit4( "color##dl_self", &GET_VARIABLE( g_variables.m_dlight_local_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "radius##dl_self", &GET_VARIABLE( g_variables.m_dlight_radius, float ), 50.f, 15000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp );
				ImGui::SliderFloat( "z offset##dl_self", &GET_VARIABLE( g_variables.m_vp_lights_dlight_local_z, float ), 0.f, 100.f, "%.0f", ImGuiSliderFlags_AlwaysClamp );
				ImGui::Separator( );

				ImGui::Checkbox( "enemies##dl_en", &GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies, bool ) );
				ImGui::ColorEdit4( "color##dl_en", &GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "radius##dl_en", &GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_radius, float ), 50.f, 800.f, "%.0f",
				                    ImGuiSliderFlags_AlwaysClamp );
				ImGui::SliderFloat( "z offset##dl_en", &GET_VARIABLE( g_variables.m_vp_lights_dlight_enemies_z, float ), 0.f, 100.f, "%.0f", ImGuiSliderFlags_AlwaysClamp );
				ImGui::Separator( );

				ImGui::Checkbox( "teammates##dl_tm", &GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates, bool ) );
				ImGui::ColorEdit4( "color##dl_tm", &GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "radius##dl_tm", &GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_radius, float ), 50.f, 800.f, "%.0f",
				                    ImGuiSliderFlags_AlwaysClamp );
				ImGui::SliderFloat( "z offset##dl_tm", &GET_VARIABLE( g_variables.m_vp_lights_dlight_teammates_z, float ), 0.f, 100.f, "%.0f",
				                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 240.f, -1.f ) );
	}
}
