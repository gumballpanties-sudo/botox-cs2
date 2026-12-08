#include "menu_internal.h"
#include "../features/world/map_geo/view.h"

/* Mori GUI\Lumia\map_visual_controls.h geometry rows ( map wireframe row belongs to the surface unit ) */
void menu_vp_mapgeo( )
{
	const auto geometry_options = [ ]( const char* id, const std::uint32_t color_var ) {
		ImGui::ColorEdit4( std::format( "color##{}", id ).c_str( ), &GET_VARIABLE( color_var, c_color ), color_picker_alpha_flags );
		ImGui::SliderFloat( std::format( "draw distance##{}", id ).c_str( ), &GET_VARIABLE( g_variables.m_map_geo_distance, float ), 64.f, 4096.f, "%.0f u",
		                    ImGuiSliderFlags_AlwaysClamp );
		ImGui::SliderFloat( std::format( "line thickness##{}", id ).c_str( ), &GET_VARIABLE( g_variables.m_map_geo_line_width, float ), .5f, 3.f, "%.1f px",
		                    ImGuiSliderFlags_AlwaysClamp );
		ImGui::Checkbox( std::format( "show geometry info##{}", id ).c_str( ), &GET_VARIABLE( g_variables.m_map_geo_info, bool ) );
		const std::string status = n_vp_mapgeo::status( );
		if ( !status.empty( ) )
			ImGui::TextWrapped( "%s", status.c_str( ) );
		ImGui::TextWrapped( "Collision lines are shown through walls. Curved shape tessellation is an approximation." );
	};

	ImGui::Checkbox( "map collision", &GET_VARIABLE( g_variables.m_map_geo_collision, bool ) );
	if ( GET_VARIABLE( g_variables.m_map_geo_collision, bool ) )
		ImGui::OptionPopup( "map collision settings", [ & ]( ) { geometry_options( "map collision", g_variables.m_map_geo_collision_color ); }, ImVec2( 220.f, -1.f ) );

	ImGui::Checkbox( "player clips", &GET_VARIABLE( g_variables.m_map_geo_clips, bool ) );
	if ( GET_VARIABLE( g_variables.m_map_geo_clips, bool ) )
		ImGui::OptionPopup( "player clips settings", [ & ]( ) { geometry_options( "player clips", g_variables.m_map_geo_clips_color ); }, ImVec2( 220.f, -1.f ) );

	ImGui::Checkbox( "seams and brushes", &GET_VARIABLE( g_variables.m_map_geo_seams, bool ) );
	if ( GET_VARIABLE( g_variables.m_map_geo_seams, bool ) )
		ImGui::OptionPopup(
			"seams and brushes settings",
			[ & ]( ) {
				geometry_options( "seams and brushes", g_variables.m_map_geo_seams_color );
				ImGui::TextWrapped( "Shows open edges, creases and shape joins in compiled collision. These are geometry candidates, not guaranteed movement exploits." );
			},
			ImVec2( 220.f, -1.f ) );
}
