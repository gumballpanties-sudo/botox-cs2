#include "menu_internal.h"

/* visuals tab, world page, "removals" group: after "instant scope" */
void menu_vp_removals( )
{
	ImGui::Checkbox( "remove zoom (1st level)", &GET_VARIABLE( g_variables.m_remove_zoom_first, bool ) );
	ImGui::Checkbox( "remove zoom (2nd level)", &GET_VARIABLE( g_variables.m_remove_zoom_second, bool ) );

	ImGui::Checkbox( "scoped fov override", &GET_VARIABLE( g_variables.m_scoped_fov_override, bool ) );
	if ( GET_VARIABLE( g_variables.m_scoped_fov_override, bool ) ) {
		ImGui::OptionPopup(
			"scoped fov override settings",
			[]( ) {
				ImGui::SliderFloat( "scoped fov##scoped fov override", &GET_VARIABLE( g_variables.m_scoped_fov, float ), 10.f, 90.f, "%.0f",
				                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "remove particles", &GET_VARIABLE( g_variables.m_remove_particles, bool ) );
	ImGui::Checkbox( "remove world", &GET_VARIABLE( g_variables.m_remove_world, bool ) );
	ImGui::Checkbox( "remove players", &GET_VARIABLE( g_variables.m_remove_players, bool ) );
	ImGui::Checkbox( "remove viewmodel", &GET_VARIABLE( g_variables.m_remove_viewmodel, bool ) );
	ImGui::Checkbox( "remove team intro", &GET_VARIABLE( g_variables.m_remove_team_intro, bool ) );
	ImGui::Checkbox( "remove view shake", &GET_VARIABLE( g_variables.m_remove_view_shake, bool ) );

	auto& overhead = GET_VARIABLE( g_variables.m_overhead_remove, std::vector< bool > );
	ImGui::MultiCombo( "override overhead info", overhead, { "remove local", "remove team" }, static_cast< int >( overhead.size( ) ) );

	ImGui::Checkbox( "lower local opacity", &GET_VARIABLE( g_variables.m_local_alpha, bool ) );
	if ( GET_VARIABLE( g_variables.m_local_alpha, bool ) ) {
		ImGui::OptionPopup(
			"lower local opacity settings",
			[]( ) {
				ImGui::SliderFloat( "opacity##local alpha", &GET_VARIABLE( g_variables.m_local_alpha_opacity, float ), 0.f, 1.f, "%.2f",
				                    ImGuiSliderFlags_AlwaysClamp );
				ImGui::Checkbox( "only when scoped##local alpha", &GET_VARIABLE( g_variables.m_local_alpha_only_scoped, bool ) );
			},
			ImVec2( 220.f, -1.f ) );
	}
}

/* visuals tab, world page, "view" group: after "bob changer" */
void menu_vp_removals_viewmodel( )
{
	ImGui::Checkbox( "disable bob and sway", &GET_VARIABLE( g_variables.m_viewmodel_steady, bool ) );
}

/* inside the "viewmodel offset settings" popup, after the roll slider */
void menu_vp_removals_viewmodel_popup( )
{
	ImGui::SliderFloat( "pitch##viewmodel", &GET_VARIABLE( g_variables.m_viewmodel_pitch, float ), -180.f, 180.f, "%.1f" );
	ImGui::SliderFloat( "yaw##viewmodel", &GET_VARIABLE( g_variables.m_viewmodel_yaw, float ), -180.f, 180.f, "%.1f" );
}

/* settings tab, "third person settings" popup, after the distance slider */
void menu_vp_removals_third_person( )
{
	ImGui::SliderFloat( "hull size##third person", &GET_VARIABLE( g_variables.m_third_person_hull, float ), 0.f, 20.f, "%.0f u",
	                    ImGuiSliderFlags_AlwaysClamp );
}
