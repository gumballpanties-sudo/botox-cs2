#include "menu_internal.h"

/* visual port 12-14 unit grenadefx: amphs world > grenades "Colorize" rows ( smoke row replaces the old "custom smoke color" row ) */
void menu_vp_grenadefx( )
{
	ImGui::Checkbox( "colorize smoke", &GET_VARIABLE( g_variables.m_custom_smoke, bool ) );
	/* the cog is always there: transparency works without the colour */
	ImGui::OptionPopup(
		"colorize smoke settings",
		[ & ]( ) {
			ImGui::ColorEdit4( "color##colorize smoke", &GET_VARIABLE( g_variables.m_custom_smoke_color, c_color ), color_picker_alpha_flags );
			ImGui::Checkbox( "smoke transparency##colorize smoke", &GET_VARIABLE( g_variables.m_vp_grenadefx_smoke_transparency, bool ) );
			if ( GET_VARIABLE( g_variables.m_vp_grenadefx_smoke_transparency, bool ) )
				ImGui::SliderFloat( "opacity##smoke transparency", &GET_VARIABLE( g_variables.m_vp_grenadefx_smoke_opacity, float ), 5.f, 100.f, "%.0f%%",
				                    ImGuiSliderFlags_AlwaysClamp );
		},
		ImVec2( 240.f, -1.f ) );

	ImGui::Checkbox( "colorize molotov", &GET_VARIABLE( g_variables.m_custom_molotov, bool ) );
	if ( GET_VARIABLE( g_variables.m_custom_molotov, bool ) ) {
		ImGui::OptionPopup(
			"colorize molotov settings",
			[ & ]( ) {
				ImGui::ColorEdit4( "color##colorize molotov", &GET_VARIABLE( g_variables.m_custom_molotov_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "brightness##colorize molotov", &GET_VARIABLE( g_variables.m_vp_grenadefx_molotov_brightness, float ), 0.2f, 4.f, "%.1fx",
				                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 240.f, -1.f ) );
	}

	ImGui::Checkbox( "colorize explosion", &GET_VARIABLE( g_variables.m_vp_grenadefx_explosion, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_grenadefx_explosion, bool ) ) {
		ImGui::OptionPopup(
			"colorize explosion settings",
			[ & ]( ) {
				ImGui::ColorEdit4( "color##colorize explosion", &GET_VARIABLE( g_variables.m_vp_grenadefx_explosion_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "brightness##colorize explosion", &GET_VARIABLE( g_variables.m_vp_grenadefx_explosion_brightness, float ), 0.2f, 4.f, "%.1fx",
				                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 240.f, -1.f ) );
	}

	ImGui::Checkbox( "colorize flash", &GET_VARIABLE( g_variables.m_vp_grenadefx_flash, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_grenadefx_flash, bool ) ) {
		ImGui::SameLine( );
		ImGui::ColorEdit4( "##colorize flash color", &GET_VARIABLE( g_variables.m_vp_grenadefx_flash_color, c_color ), color_picker_alpha_flags );
	}
}
