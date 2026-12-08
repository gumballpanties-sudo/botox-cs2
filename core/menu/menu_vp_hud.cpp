#include "menu_internal.h"

/* velocity port 12-07 unit hud rows ( n_vp_hud ): scope overlay = screen > crosshair, hat = world > effects, rest = screen > hud */
void menu_vp_hud_scope( )
{
	ImGui::Checkbox( "scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay, bool ) );
	if ( GET_VARIABLE( g_variables.m_scope_overlay, bool ) ) {
		ImGui::OptionPopup(
			"scope overlay settings",
			[ & ]( ) {
				ImGui::SliderFloat( "line length##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_line_length, float ), 10.f, 500.f, "%.0f" );
				ImGui::SliderFloat( "gap##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_gap, float ), 0.f, 50.f, "%.0f" );
				ImGui::SliderFloat( "thickness##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_thickness, float ), 0.5f, 5.f, "%.2f" );
				ImGui::SliderFloat( "anim speed##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_anim_speed, float ), 1.f, 30.f, "%.0f" );
				ImGui::ColorEdit4( "color##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_color, c_color ), color_picker_alpha_flags );
				ImGui::Checkbox( "fade in##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_fade_in, bool ) );
				ImGui::Checkbox( "glow##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_glow, bool ) );
				if ( GET_VARIABLE( g_variables.m_scope_overlay_glow, bool ) )
					ImGui::SliderFloat( "glow strength##scope overlay", &GET_VARIABLE( g_variables.m_scope_overlay_glow_strength, float ), 0.1f, 1.f, "%.2f" );
			},
			ImVec2( 220.f, -1.f ) );
	}
}

void menu_vp_hud_hat( )
{
	ImGui::Checkbox( "hat", &GET_VARIABLE( g_variables.m_hat, bool ) );
	if ( GET_VARIABLE( g_variables.m_hat, bool ) ) {
		ImGui::OptionPopup(
			"hat settings",
			[ & ]( ) {
				ImGui::Combo( "type##hat", &GET_VARIABLE( g_variables.m_hat_type, int ), "kasa\0bucket\0" );
				ImGui::ColorEdit4( "color##hat", &GET_VARIABLE( g_variables.m_hat_color, c_color ), color_picker_alpha_flags );
				ImGui::ColorEdit4( "secondary color##hat", &GET_VARIABLE( g_variables.m_hat_secondary_color, c_color ), color_picker_alpha_flags );
				ImGui::Checkbox( "glow##hat", &GET_VARIABLE( g_variables.m_hat_glow, bool ) );
				if ( GET_VARIABLE( g_variables.m_hat_glow, bool ) )
					ImGui::SliderFloat( "glow strength##hat", &GET_VARIABLE( g_variables.m_hat_glow_strength, float ), 0.1f, 1.f, "%.2f" );
			},
			ImVec2( 220.f, -1.f ) );
	}
}

void menu_vp_hud_misc( )
{
	safe_checkbox( "reveal radar", &GET_VARIABLE( g_variables.m_reveal_radar, bool ) );

	ImGui::Checkbox( "scoreboard weapons", &GET_VARIABLE( g_variables.m_scoreboard_weapons, bool ) );
	if ( GET_VARIABLE( g_variables.m_scoreboard_weapons, bool ) ) {
		ImGui::SameLine( );
		ImGui::ColorEdit4( "##scoreboard weapons color", &GET_VARIABLE( g_variables.m_scoreboard_weapons_color, c_color ), color_picker_alpha_flags );
	}
}
