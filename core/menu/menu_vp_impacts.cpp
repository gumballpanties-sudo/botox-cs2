#include "menu_internal.h"

/* velocity misc > impacts rows ( menu.misc.cpp ), visuals > world > effects. logs removed 12-08; particle tracer = bullet tracers style,
   death fade = death particles type */
void menu_vp_impacts( )
{
	ImGui::Checkbox( "impact effect##vpimp", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact, bool ) ) {
		ImGui::OptionPopup(
			"impact effect settings##vpimp",
			[ ]( ) {
				ImGui::Combo( "type##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int ), "overlay\0sparks\0both\0" );
				const int type = GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_type, int );
				if ( type != 1 ) {
					ImGui::SliderFloat( "duration##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_duration, float ), 0.1f, 5.f, "%.1f s",
					                    ImGuiSliderFlags_AlwaysClamp );
					ImGui::ColorEdit4( "fill##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_fill_color, c_color ), color_picker_alpha_flags );
					ImGui::ColorEdit4( "edge##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_edge_color, c_color ), color_picker_alpha_flags );
					ImGui::Checkbox( "glow##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_glow, bool ) );
					if ( GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_glow, bool ) )
						ImGui::SliderFloat( "glow strength##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_glow_strength, float ), 0.1f, 1.f,
						                    "%.2f", ImGuiSliderFlags_AlwaysClamp );
				}
				if ( type != 0 )
					ImGui::ColorEdit4( "spark##vpimpbulletfx", &GET_VARIABLE( g_variables.m_vp_impacts_bullet_impact_spark_color, c_color ),
					                   color_picker_no_alpha_flags );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "velocity hit marker##vpimp", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_impacts_hit_marker, bool ) ) {
		ImGui::OptionPopup(
			"velocity hit marker settings##vpimp",
			[ ]( ) {
				ImGui::Combo( "type##vpimphm", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_type, int ), "classic\0damage\0both\0" );
				ImGui::SliderFloat( "duration##vpimphm", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_duration, float ), 0.1f, 5.f, "%.1f s",
				                    ImGuiSliderFlags_AlwaysClamp );
				ImGui::ColorEdit4( "color##vpimphm", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_color, c_color ), color_picker_alpha_flags );
				ImGui::Checkbox( "glow##vpimphm", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_glow, bool ) );
				if ( GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_glow, bool ) )
					ImGui::SliderFloat( "glow strength##vpimphm", &GET_VARIABLE( g_variables.m_vp_impacts_hit_marker_glow_strength, float ), 0.1f, 1.f, "%.2f",
					                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "hit effect##vpimp", &GET_VARIABLE( g_variables.m_vp_impacts_hit_effect, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_impacts_hit_effect, bool ) ) {
		ImGui::OptionPopup(
			"hit effect settings##vpimp",
			[ ]( ) {
				ImGui::ColorEdit4( "color##vpimphitfx", &GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_color, c_color ), color_picker_no_alpha_flags );
				ImGui::SliderFloat( "duration##vpimphitfx", &GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_duration, float ), 0.1f, 5.f, "%.1f s",
				                    ImGuiSliderFlags_AlwaysClamp );
				ImGui::SliderFloat( "strength##vpimphitfx", &GET_VARIABLE( g_variables.m_vp_impacts_hit_effect_strength, float ), 1.f, 100.f, "%.0f%%",
				                    ImGuiSliderFlags_AlwaysClamp );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "death sound##vpimp", &GET_VARIABLE( g_variables.m_vp_impacts_death_sound, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_impacts_death_sound, bool ) ) {
		ImGui::OptionPopup(
			"death sound settings##vpimp",
			[ ]( ) {
				ImGui::Combo( "type##vpimpds", &GET_VARIABLE( g_variables.m_vp_impacts_death_sound_type, int ),
				              "shop click\0home click\0bell\0killcard\0bullet casing\0coin pickup\0item drop\0popcan\0key press\0custom\0" );
				ImGui::SliderFloat( "volume##vpimpds", &GET_VARIABLE( g_variables.m_vp_impacts_death_sound_volume, float ), 1.f, 100.f, "%.0f%%",
				                    ImGuiSliderFlags_AlwaysClamp );
				if ( GET_VARIABLE( g_variables.m_vp_impacts_death_sound_type, int ) == 9 )
					sound_file_combo( "sound##vpimpds", GET_VARIABLE( g_variables.m_vp_impacts_death_sound_custom, std::string ) );
			},
			ImVec2( 220.f, -1.f ) );
	}
}
