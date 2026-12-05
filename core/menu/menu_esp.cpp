#include "menu_esp_materials.h"
#include "menu_esp_state.h"
#include "menu_internal.h"

void esp_ui::draw_page( )
{
	constexpr int bar_side_corner      = 4;
	constexpr int avatar_position_head = 3;
	menu_columns_begin( );

	if ( menu_group_begin( "players" ) ) {
		ImGui::Checkbox( "esp preview", &GET_VARIABLE( g_variables.m_players_preview, bool ) );
		ImGui::Checkbox( "players", &GET_VARIABLE( g_variables.m_players, bool ) );
		if ( GET_VARIABLE( g_variables.m_players, bool ) ) {
			ImGui::OptionPopup(
				"esp settings##player esp settings",
				[ & ]( ) {
					ImGui::Label( "esp keybind" );
					ImGui::Keybind( "esp key##players", &GET_VARIABLE( g_variables.m_players_key, key_bind_t ) );

					ImGui::Checkbox( "include teammates", &GET_VARIABLE( g_variables.m_players_teammates, bool ) );

					ImGui::SliderFloat( "max distance##player esp", &GET_VARIABLE( g_variables.m_players_max_distance, float ), 0.f, 6000.f, "%.0f u", ImGuiSliderFlags_AlwaysClamp );

					if ( GET_VARIABLE( g_variables.m_players_max_distance, float ) > 0.f )
						ImGui::Checkbox( "fade with distance", &GET_VARIABLE( g_variables.m_players_distance_fade, bool ) );

					ImGui::Checkbox( "only on sound", &GET_VARIABLE( g_variables.m_players_sound_only, bool ) );

					if ( GET_VARIABLE( g_variables.m_players_sound_only, bool ) ) {
						ImGui::SliderFloat( "sound duration##player esp", &GET_VARIABLE( g_variables.m_players_sound_duration, float ), 0.2f, 5.f, "%.1f s" );
						ImGui::Checkbox( "sound fade##player esp", &GET_VARIABLE( g_variables.m_players_sound_fade, bool ) );

						ImGui::SliderFloat( "min volume##sound esp players", &GET_VARIABLE( g_variables.m_sound_esp_min_volume, float ), 0.f, 1.f, "%.2f",
					                        ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "sound max distance##sound esp players", &GET_VARIABLE( g_variables.m_sound_esp_max_distance, float ), 0.f, 6000.f, "%.0f u",
					                        ImGuiSliderFlags_AlwaysClamp );
					}
				},
				ImVec2( 220.f, -1.f ) );

			ImGui::Checkbox( "bounding box##player", &GET_VARIABLE( g_variables.m_players_box, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_box, bool ) ) {
				ImGui::OptionPopup(
					"bounding box settings##player bounding box settings",
					[ & ]( ) {
						ImGui::Checkbox( "visibility colors##player box", &GET_VARIABLE( g_variables.m_players_box_visibility_colors, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_box_visibility_colors, bool ) ) {
							ImGui::ColorEdit4( "visible##player box visible color", &GET_VARIABLE( g_variables.m_players_box_visible_color, c_color ), color_picker_alpha_flags );
							ImGui::ColorEdit4( "invisible##player box invisible color", &GET_VARIABLE( g_variables.m_players_box_invisible_color, c_color ), color_picker_alpha_flags );
						} else {
							ImGui::ColorEdit4( "box color##player bounding box color", &GET_VARIABLE( g_variables.m_players_box_color, c_color ), color_picker_alpha_flags );
						}

						ImGui::Checkbox( "3d bounding box##player", &GET_VARIABLE( g_variables.m_players_box_3d, bool ) );

						if ( !GET_VARIABLE( g_variables.m_players_box_3d, bool ) )
							ImGui::Checkbox( "corner bounding box##player", &GET_VARIABLE( g_variables.m_players_box_corner, bool ) );

						ImGui::SliderFloat( "thickness##player box thickness", &GET_VARIABLE( g_variables.m_players_box_thickness, float ), 1.f, 5.f, "%.0f px",
					                        ImGuiSliderFlags_AlwaysClamp );

						ImGui::SliderFloat( "rounding##player box rounding", &GET_VARIABLE( g_variables.m_players_box_rounding, float ), 0.f, 20.f, "%.0f px",
					                        ImGuiSliderFlags_AlwaysClamp );

						ImGui::Checkbox( "bounding box outline##player", &GET_VARIABLE( g_variables.m_players_box_outline, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_box_outline, bool ) ) {
							ImGui::ColorEdit4( "outline color##player bounding box outline color", &GET_VARIABLE( g_variables.m_players_box_outline_color, c_color ),
						                       color_picker_alpha_flags );

							ImGui::SliderFloat( "outline thickness##player box outline thickness", &GET_VARIABLE( g_variables.m_players_box_outline_thickness, float ), 1.f, 5.f,
						                        "%.0f px", ImGuiSliderFlags_AlwaysClamp );

							if ( !GET_VARIABLE( g_variables.m_players_box_corner, bool ) && !GET_VARIABLE( g_variables.m_players_box_3d, bool ) )
								ImGui::Combo( "outline side##player box outline side", &GET_VARIABLE( g_variables.m_players_box_outline_side, int ), "inside\0outside\0both\0" );
						}
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "box fill##player", &GET_VARIABLE( g_variables.m_players_box_fill, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_box_fill, bool ) ) {
				ImGui::OptionPopup(
					"box fill settings##player box fill settings",
					[ & ]( ) {
						ImGui::ColorEdit4( GET_VARIABLE( g_variables.m_players_box_fill_gradient, bool ) ? "top color##player box fill color" : "fill color##player box fill color",
					                       &GET_VARIABLE( g_variables.m_players_box_fill_color, c_color ), color_picker_alpha_flags );

						ImGui::Checkbox( "gradient##player box fill", &GET_VARIABLE( g_variables.m_players_box_fill_gradient, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_box_fill_gradient, bool ) )
							ImGui::ColorEdit4( "bottom color##player box fill bottom color", &GET_VARIABLE( g_variables.m_players_box_fill_bottom_color, c_color ),
						                       color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "name##player", &GET_VARIABLE( g_variables.m_players_name, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_name, bool ) ) {
				ImGui::OptionPopup(
					"name settings##player name settings",
					[ & ]( ) {
						ImGui::Combo( "position##player name", &GET_VARIABLE( g_variables.m_players_name_position, int ), "above box\0below box\0inside top\0inside bottom\0" );

						ImGui::Checkbox( "visibility colors##player name", &GET_VARIABLE( g_variables.m_players_name_visibility_colors, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_name_visibility_colors, bool ) ) {
							ImGui::ColorEdit4( "visible##player name visible color", &GET_VARIABLE( g_variables.m_players_name_visible_color, c_color ), color_picker_alpha_flags );
							ImGui::ColorEdit4( "invisible##player name invisible color", &GET_VARIABLE( g_variables.m_players_name_invisible_color, c_color ), color_picker_alpha_flags );
						} else {
							ImGui::ColorEdit4( "name color##player name color", &GET_VARIABLE( g_variables.m_players_name_color, c_color ), color_picker_alpha_flags );
						}
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "health bar##player", &GET_VARIABLE( g_variables.m_players_health_bar, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_health_bar, bool ) ) {
				ImGui::OptionPopup(
					"health bar settings##player health bar settings",
					[ & ]( ) {
						ImGui::Combo( "bar style##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_style, int ), "default\0interwebz\0" );
						const bool interwebz = GET_VARIABLE( g_variables.m_players_health_bar_style, int ) == 1;

						if ( !interwebz )
							ImGui::Combo( "bar side##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_side, int ), "left\0right\0top\0bottom\0corner\0" );

						if ( !interwebz && GET_VARIABLE( g_variables.m_players_health_bar_side, int ) == bar_side_corner )
							ImGui::Combo( "which corner##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_corner_pick, int ),
						                  "bottom left\0bottom right\0top left\0top right\0" );

						if ( !interwebz && GET_VARIABLE( g_variables.m_players_health_bar_side, int ) == bar_side_corner && !GET_VARIABLE( g_variables.m_players_box, bool ) ) {
							ImGui::SliderFloat( "corner rounding##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_corner_rounding, float ), 0.f, 20.f, "%.0f px",
						                        ImGuiSliderFlags_AlwaysClamp );
							ImGui::SliderFloat( "corner size##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_corner_size, float ), 0.1f, 1.f, "%.2f",
						                        ImGuiSliderFlags_AlwaysClamp );
						}

						if ( !interwebz ) {
							ImGui::SliderFloat( "bar thickness##player health bar", &GET_VARIABLE( g_variables.m_players_health_bar_thickness, float ), 1.f, 10.f, "%.0f px",
						                        ImGuiSliderFlags_AlwaysClamp );

							ImGui::Checkbox( "health bar outline", &GET_VARIABLE( g_variables.m_players_health_bar_outline, bool ) );
						}
						ImGui::Checkbox( "custom health bar color", &GET_VARIABLE( g_variables.m_players_health_bar_custom_color, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_health_bar_custom_color, bool ) ) {
							ImGui::ColorEdit4( !interwebz && GET_VARIABLE( g_variables.m_players_health_bar_gradient, bool ) ? "top color##health bar color"
						                                                                   : "bar color##health bar color",
						                       &GET_VARIABLE( g_variables.m_players_health_bar_color, c_color ), color_picker_alpha_flags );

							if ( !interwebz )
								ImGui::Checkbox( "gradient##health bar", &GET_VARIABLE( g_variables.m_players_health_bar_gradient, bool ) );

							if ( !interwebz && GET_VARIABLE( g_variables.m_players_health_bar_gradient, bool ) )
								ImGui::ColorEdit4( "bottom color##health bar bottom color", &GET_VARIABLE( g_variables.m_players_health_bar_bottom_color, c_color ),
							                       color_picker_alpha_flags );
						}

						ImGui::ColorEdit4( "background color##health bar background color", &GET_VARIABLE( g_variables.m_players_health_bar_bg_color, c_color ),
					                       color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "health number##player", &GET_VARIABLE( g_variables.m_players_health_text, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_health_text, bool ) ) {
				ImGui::OptionPopup(
					"health number settings##player health number settings",
					[ & ]( ) {
						ImGui::Checkbox( "health number suffix", &GET_VARIABLE( g_variables.m_players_health_suffix, bool ) );
						ImGui::Combo( "health number style", &GET_VARIABLE( g_variables.m_players_health_text_style, int ), "standalone bottom\0follow health bar\0" );

						ImGui::Checkbox( "custom health number color", &GET_VARIABLE( g_variables.m_players_health_text_custom_color, bool ) );

						if ( GET_VARIABLE( g_variables.m_players_health_text_custom_color, bool ) )
							ImGui::ColorEdit4( "number color##player health number color", &GET_VARIABLE( g_variables.m_players_health_text_color, c_color ), color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "weapon name##player", &GET_VARIABLE( g_variables.m_weapon_name, bool ) );
			if ( GET_VARIABLE( g_variables.m_weapon_name, bool ) ) {
				ImGui::SameLine( );
				ImGui::ColorEdit4( "##weapon name color", &GET_VARIABLE( g_variables.m_weapon_name_color, c_color ), color_picker_alpha_flags );
			}

			ImGui::Checkbox( "weapon icon##player", &GET_VARIABLE( g_variables.m_weapon_icon, bool ) );
			if ( GET_VARIABLE( g_variables.m_weapon_icon, bool ) ) {
				ImGui::SameLine( );
				ImGui::ColorEdit4( "##weapon icon color", &GET_VARIABLE( g_variables.m_weapon_icon_color, c_color ), color_picker_alpha_flags );
			}

			ImGui::Checkbox( "weapon ammo bar##player", &GET_VARIABLE( g_variables.m_player_ammo_bar, bool ) );
			if ( GET_VARIABLE( g_variables.m_player_ammo_bar, bool ) ) {
				ImGui::SameLine( );
				ImGui::ColorEdit4( "##player ammo bar color", &GET_VARIABLE( g_variables.m_player_ammo_bar_color, c_color ), color_picker_alpha_flags );
			}

			ImGui::Checkbox( "distance##player", &GET_VARIABLE( g_variables.m_players_distance, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_distance, bool ) ) {
				ImGui::OptionPopup(
					"distance settings##player distance settings",
					[ & ]( ) {
						ImGui::Combo( "unit##player distance", &GET_VARIABLE( g_variables.m_players_distance_unit, int ), "meters\0units\0feet\0" );

						ImGui::ColorEdit4( "distance color##player distance color", &GET_VARIABLE( g_variables.m_players_distance_color, c_color ), color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}

			ImGui::Checkbox( "flags##player", &GET_VARIABLE( g_variables.m_players_flags, bool ) );
			if ( GET_VARIABLE( g_variables.m_players_flags, bool ) ) {
				ImGui::OptionPopup(
					"flag settings##player flag settings",
					[ & ]( ) {
						ImGui::MultiCombo( "flags##player flag list", GET_VARIABLE( g_variables.m_player_flags, std::vector< bool > ),
					                       { "money", "armor", "helmet", "defuse kit", "defusing", "walking", "scoped", "flashed", "carrying bomb",
					                         "grabbing hostage", "immune", "wallbangable", "flashkill" },
					                       GET_VARIABLE( g_variables.m_player_flags, std::vector< bool > ).size( ) );

						ImGui::ColorEdit4( "flag color##player flag color", &GET_VARIABLE( g_variables.m_players_flags_color, c_color ), color_picker_alpha_flags );

						ImGui::ColorEdit4( "alert color##player flag alert color", &GET_VARIABLE( g_variables.m_players_flags_alert_color, c_color ), color_picker_alpha_flags );
					},
					ImVec2( 220.f, -1.f ) );
			}
		}

		ImGui::BeginDisabled( !GET_VARIABLE( g_variables.m_players, bool ) );

		ImGui::Checkbox( "player skeleton", &GET_VARIABLE( g_variables.m_players_skeleton, bool ) );
		if ( GET_VARIABLE( g_variables.m_players_skeleton, bool ) ) {
			ImGui::OptionPopup(
				"skeleton settings##player skeleton settings",
				[ & ]( ) {
					ImGui::Checkbox( "visibility colors##player skeleton", &GET_VARIABLE( g_variables.m_players_skeleton_visibility_colors, bool ) );

					if ( GET_VARIABLE( g_variables.m_players_skeleton_visibility_colors, bool ) ) {
						ImGui::ColorEdit4( "visible##player skeleton visible color", &GET_VARIABLE( g_variables.m_players_skeleton_visible_color, c_color ), color_picker_alpha_flags );
						ImGui::ColorEdit4( "invisible##player skeleton invisible color", &GET_VARIABLE( g_variables.m_players_skeleton_invisible_color, c_color ),
					                       color_picker_alpha_flags );
					} else {
						ImGui::ColorEdit4( "skeleton color##player skeleton color", &GET_VARIABLE( g_variables.m_players_skeleton_color, c_color ), color_picker_alpha_flags );
					}

					ImGui::Combo( "skeleton type##player skeleton", &GET_VARIABLE( g_variables.m_players_skeleton_type, int ), "normal\0lag compensated\0smooth\0" );
					ImGui::SliderFloat( "thickness##player skeleton", &GET_VARIABLE( g_variables.m_players_skeleton_thickness, float ), 0.5f, 5.f, "%.1f px",
				                        ImGuiSliderFlags_AlwaysClamp );
					ImGui::Checkbox( "circle joints##player skeleton", &GET_VARIABLE( g_variables.m_players_skeleton_circle_joints, bool ) );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "line of sight", &GET_VARIABLE( g_variables.m_players_line_of_sight, bool ) );
		if ( GET_VARIABLE( g_variables.m_players_line_of_sight, bool ) ) {
			ImGui::SameLine( );
			ImGui::ColorEdit4( "##line of sight color", &GET_VARIABLE( g_variables.m_players_line_of_sight_color, c_color ), color_picker_alpha_flags );
		}

		ImGui::Checkbox( "show hitboxes", &GET_VARIABLE( g_variables.m_players_hitboxes, bool ) );
		if ( GET_VARIABLE( g_variables.m_players_hitboxes, bool ) ) {
			ImGui::OptionPopup(
				"hitboxes settings##player hitboxes settings",
				[ & ]( ) {
					ImGui::Combo( "show##player hitboxes", &GET_VARIABLE( g_variables.m_players_hitboxes_mode, int ), "always\0on hit\0" );
					ImGui::ColorEdit4( "color##player hitboxes color", &GET_VARIABLE( g_variables.m_players_hitboxes_color, c_color ), color_picker_alpha_flags );
					ImGui::SliderFloat( "thickness##player hitboxes", &GET_VARIABLE( g_variables.m_players_hitboxes_thickness, float ), 0.5f, 5.f, "%.1f px",
				                        ImGuiSliderFlags_AlwaysClamp );
					if ( GET_VARIABLE( g_variables.m_players_hitboxes_mode, int ) == 1 )
						ImGui::SliderFloat( "duration##player hitboxes", &GET_VARIABLE( g_variables.m_players_hitboxes_duration, float ), 0.1f, 10.f, "%.1f s",
					                        ImGuiSliderFlags_AlwaysClamp );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "player glow", &GET_VARIABLE( g_variables.m_glow_enable, bool ) );
		if ( GET_VARIABLE( g_variables.m_glow_enable, bool ) ) {
			ImGui::OptionPopup(
				"player glow settings",
				[ & ]( ) {
					const bool legacy   = GET_VARIABLE( g_variables.m_glow_legacy, bool );
					const bool gradient = !legacy && GET_VARIABLE( g_variables.m_glow_gradient, bool );

					ImGui::ColorEdit4( gradient ? "visible inner##player vis glow color" : "player visible##player vis glow color", &GET_VARIABLE( g_variables.m_glow_vis_color, c_color ),
				                       color_picker_alpha_flags );

					if ( gradient )
						ImGui::ColorEdit4( "visible outer##player vis glow outer color", &GET_VARIABLE( g_variables.m_glow_vis_outer_color, c_color ), color_picker_alpha_flags );

					ImGui::ColorEdit4( gradient ? "invisible inner##player invis glow color" : "player invisible##player invis glow color",
				                       &GET_VARIABLE( g_variables.m_glow_invis_color, c_color ), color_picker_alpha_flags );

					if ( gradient )
						ImGui::ColorEdit4( "invisible outer##player invis glow outer color", &GET_VARIABLE( g_variables.m_glow_invis_outer_color, c_color ), color_picker_alpha_flags );

					ImGui::Checkbox( "accent wave##player glow", &GET_VARIABLE( g_variables.m_glow_wave, bool ) );
					if ( GET_VARIABLE( g_variables.m_glow_wave, bool ) ) {
						ImGui::ColorEdit4( "wave color##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_color, c_color ), color_picker_no_alpha_flags );
						ImGui::SliderFloat( "wave speed##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_speed, float ), 0.05f, 4.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp );
						if ( !legacy )
							ImGui::SliderFloat( "wave size##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_size, float ), 0.05f, 2.f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "wave strength##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_strength, float ), 0.f, 1.f, "%.2f",
					                        ImGuiSliderFlags_AlwaysClamp );
						if ( !legacy ) {
							ImGui::SliderFloat( "wave angle##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_angle, float ), -180.f, 180.f, "%.0f deg",
						                        ImGuiSliderFlags_AlwaysClamp );
							ImGui::Checkbox( "follow player##player glow wave", &GET_VARIABLE( g_variables.m_glow_wave_player, bool ) );
						}
					}

					ImGui::Checkbox( "edge pulse##player glow", &GET_VARIABLE( g_variables.m_glow_pulse, bool ) );
					if ( GET_VARIABLE( g_variables.m_glow_pulse, bool ) ) {
						ImGui::SliderFloat( "pulse speed##player glow pulse", &GET_VARIABLE( g_variables.m_glow_pulse_speed, float ), 0.1f, 4.f, "%.1fx", ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "pulse min##player glow pulse", &GET_VARIABLE( g_variables.m_glow_pulse_min, float ), 0.f, 95.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp );
					}

					ImGui::Checkbox( "legacy##player glow", &GET_VARIABLE( g_variables.m_glow_legacy, bool ) );
					if ( legacy ) {
						ImGui::Combo( "style##player glow legacy", &GET_VARIABLE( g_variables.m_glow_legacy_style, int ), "default\0rim\0outline\0pulse\0" );
						return;
					}

					ImGui::Checkbox( "normal blending##player glow", &GET_VARIABLE( g_variables.m_glow_normal_blend, bool ) );

					if ( GET_VARIABLE( g_variables.m_glow_normal_blend, bool ) )
						ImGui::SliderFloat( "thickness##player glow", &GET_VARIABLE( g_variables.m_glow_thickness, float ), 2.f, 30.f, "%.0f px", ImGuiSliderFlags_AlwaysClamp );

					ImGui::Checkbox( "gradient##player glow", &GET_VARIABLE( g_variables.m_glow_gradient, bool ) );

					if ( gradient )
						ImGui::SliderFloat( "inner size##player glow gradient", &GET_VARIABLE( g_variables.m_glow_gradient_inner, float ), 0.f, 100.f, "%.0f%%",
					                        ImGuiSliderFlags_AlwaysClamp );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "player stencil", &GET_VARIABLE( g_variables.m_players_stencil, bool ) );
		if ( GET_VARIABLE( g_variables.m_players_stencil, bool ) ) {
			ImGui::OptionPopup(
				"player stencil settings",
				[ & ]( ) {
					ImGui::ColorEdit4( "player visible##player stencil vis color", &GET_VARIABLE( g_variables.m_players_stencil_vis_color, c_color ), color_picker_alpha_flags );
					ImGui::ColorEdit4( "player invisible##player stencil invis color", &GET_VARIABLE( g_variables.m_players_stencil_invis_color, c_color ), color_picker_alpha_flags );
					ImGui::SliderFloat( "thickness##player stencil", &GET_VARIABLE( g_variables.m_players_stencil_thickness, float ), 0.5f, 8.f, "%.1f px",
				                        ImGuiSliderFlags_AlwaysClamp );

					ImGui::Checkbox( "accent wave##player stencil", &GET_VARIABLE( g_variables.m_players_stencil_wave, bool ) );
					if ( GET_VARIABLE( g_variables.m_players_stencil_wave, bool ) ) {
						ImGui::ColorEdit4( "wave color##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_color, c_color ), color_picker_no_alpha_flags );
						ImGui::SliderFloat( "wave speed##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_speed, float ), 0.05f, 4.f, "%.2fx",
					                        ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "wave size##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_size, float ), 0.05f, 2.f, "%.2f",
					                        ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "wave strength##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_strength, float ), 0.f, 1.f, "%.2f",
					                        ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "wave angle##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_angle, float ), -180.f, 180.f, "%.0f deg",
					                        ImGuiSliderFlags_AlwaysClamp );
						ImGui::Checkbox( "follow player##player stencil wave", &GET_VARIABLE( g_variables.m_players_stencil_wave_player, bool ) );
					}
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "internal player glow", &GET_VARIABLE( g_variables.m_inner_glow, bool ) );
		if ( GET_VARIABLE( g_variables.m_inner_glow, bool ) ) {
			ImGui::OptionPopup(
				"internal player glow settings",
				[ & ]( ) {
					ImGui::ColorEdit4( "player visible##inner glow vis color", &GET_VARIABLE( g_variables.m_inner_glow_vis_color, c_color ), color_picker_alpha_flags );
					ImGui::ColorEdit4( "player invisible##inner glow invis color", &GET_VARIABLE( g_variables.m_inner_glow_invis_color, c_color ), color_picker_alpha_flags );
					ImGui::Checkbox( "follow bones##inner glow", &GET_VARIABLE( g_variables.m_inner_glow_bones, bool ) );
					if ( GET_VARIABLE( g_variables.m_inner_glow_bones, bool ) )
						ImGui::SliderFloat( "width##inner glow", &GET_VARIABLE( g_variables.m_inner_glow_bone_width, float ), 10.f, 150.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp );
					else
						ImGui::SliderFloat( "size##inner glow", &GET_VARIABLE( g_variables.m_inner_glow_size, float ), 2.f, 30.f, "%.0f px", ImGuiSliderFlags_AlwaysClamp );
					ImGui::SliderFloat( "intensity##inner glow", &GET_VARIABLE( g_variables.m_inner_glow_intensity, float ), 0.25f, 4.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::EndDisabled( );

		ImGui::BeginDisabled( !GET_VARIABLE( g_variables.m_players, bool ) );

		ImGui::Checkbox( "lag compensated trail", &GET_VARIABLE( g_variables.m_players_backtrack_trail, bool ) );
		ImGui::Checkbox( "player avatar", &GET_VARIABLE( g_variables.m_players_avatar, bool ) );
		if ( GET_VARIABLE( g_variables.m_players_avatar, bool ) ) {
			ImGui::OptionPopup(
				"avatar settings##player avatar settings",
				[ & ]( ) {
					ImGui::Combo( "position##player avatar", &GET_VARIABLE( g_variables.m_players_avatar_position, int ), "next to name\0above box\0below box\0cover head\0" );

					if ( GET_VARIABLE( g_variables.m_players_avatar_position, int ) == avatar_position_head )
						ImGui::SliderFloat( "head scale##player avatar", &GET_VARIABLE( g_variables.m_players_avatar_head_scale, float ), 0.25f, 3.f, "%.2fx",
					                        ImGuiSliderFlags_AlwaysClamp );
					else
						ImGui::SliderFloat( "avatar size##player avatar", &GET_VARIABLE( g_variables.m_players_avatar_size, float ), 6.f, 40.f, "%.0f px",
					                        ImGuiSliderFlags_AlwaysClamp );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "damage numbers", &GET_VARIABLE( g_variables.m_damage_numbers, bool ) );
		if ( GET_VARIABLE( g_variables.m_damage_numbers, bool ) ) {
			ImGui::OptionPopup(
				"damage numbers settings",
				[ & ]( ) {
					ImGui::ColorEdit4( "damage numbers color##damage numbers color", &GET_VARIABLE( g_variables.m_damage_numbers_color, c_color ), color_picker_alpha_flags );
					ImGui::SliderFloat( "duration", &GET_VARIABLE( g_variables.m_damage_numbers_duration, float ), 0.2f, 5.f, "%.1f s" );
					ImGui::SliderFloat( "rise speed", &GET_VARIABLE( g_variables.m_damage_numbers_speed, float ), 0.f, 100.f, "%.0f u/s" );
					ImGui::Checkbox( "stack fast hits", &GET_VARIABLE( g_variables.m_damage_numbers_stack, bool ) );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( ( "out of fov arrows" ), &GET_VARIABLE( g_variables.m_out_of_fov_arrows, bool ) );
		if ( GET_VARIABLE( g_variables.m_out_of_fov_arrows, bool ) ) {
			ImGui::OptionPopup(
				"fov arrows settings",
				[ & ]( ) {
					ImGui::Combo( "arrows show##out of fov arrows type", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_type, int ), "players\0enemy sounds\0players + sounds\0" );

					const int arrows_type = GET_VARIABLE( g_variables.m_out_of_fov_arrows_type, int );

					if ( arrows_type != 1 ) {
						ImGui::ColorEdit4( "visible color##out of fov arrows color", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_color, c_color ), color_picker_alpha_flags );
						ImGui::ColorEdit4( "behind wall color##out of fov arrows wall color", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_wall_color, c_color ),
					                       color_picker_alpha_flags );
					}

					if ( arrows_type != 0 ) {
						ImGui::ColorEdit4( "sound color##out of fov arrows sound color", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_sound_color, c_color ), color_picker_alpha_flags );
						ImGui::SliderFloat( "sound arrow duration", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_sound_duration, float ), 0.2f, 5.f, "%.1f s" );
						ImGui::Checkbox( "sound arrow fade", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_sound_fade, bool ) );

						ImGui::SliderFloat( "min volume##sound esp arrows", &GET_VARIABLE( g_variables.m_sound_esp_min_volume, float ), 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
						ImGui::SliderFloat( "max distance##sound esp arrows", &GET_VARIABLE( g_variables.m_sound_esp_max_distance, float ), 0.f, 6000.f, "%.0f u",
					                        ImGuiSliderFlags_AlwaysClamp );
					}

					ImGui::Combo( "arrows style##out of fov arrows style", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_style, int ), "default\0interium\0" );
					ImGui::SliderFloat( "arrows width", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_width, float ), 1.f, 60.f, "%.1f px" );
					ImGui::SliderFloat( "arrows height", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_height, float ), 1.f, 60.f, "%.1f px" );
					ImGui::SliderInt( "arrows distance", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_distance, int ), 10, 500, "%d px" );
					if ( arrows_type != 1 )
						ImGui::Checkbox( "player avatars", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_avatar, bool ) );

					ImGui::Checkbox( "follow aspect ratio", &GET_VARIABLE( g_variables.m_out_of_fov_arrows_aspect, bool ) );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::EndDisabled( );
	}
	menu_group_end( );

	if ( menu_group_begin( "edicts" ) ) {
		ImGui::Checkbox( "dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons, bool ) );
		if ( GET_VARIABLE( g_variables.m_dropped_weapons, bool ) ) {
			ImGui::OptionPopup(
				"dropped weapons settings",
				[ & ]( ) {
					ImGui::Checkbox( "bounding box##dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons_box, bool ) );
					if ( GET_VARIABLE( g_variables.m_dropped_weapons_box, bool ) ) {
						ImGui::ColorEdit4( "box color##dropped weapons bounding box color", &GET_VARIABLE( g_variables.m_dropped_weapons_box_color, c_color ), color_picker_alpha_flags );

						ImGui::Checkbox( "corner bounding box##dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons_box_corner, bool ) );
						ImGui::Checkbox( "bounding box outline##dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons_box_outline, bool ) );

						if ( GET_VARIABLE( g_variables.m_dropped_weapons_box_outline, bool ) )
							ImGui::ColorEdit4( "outline color##dropped weapons bounding box outline color", &GET_VARIABLE( g_variables.m_dropped_weapons_box_outline_color, c_color ),
						                       color_picker_alpha_flags );
					}

					ImGui::Checkbox( "name##dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons_name, bool ) );
					if ( GET_VARIABLE( g_variables.m_dropped_weapons_name, bool ) ) {
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##dropped weapons name color", &GET_VARIABLE( g_variables.m_dropped_weapons_name_color, c_color ), color_picker_alpha_flags );
					}

					ImGui::Checkbox( "icons##dropped weapons icon", &GET_VARIABLE( g_variables.m_dropped_weapons_icon, bool ) );
					if ( GET_VARIABLE( g_variables.m_dropped_weapons_icon, bool ) ) {
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##dropped weapons icon color", &GET_VARIABLE( g_variables.m_dropped_weapons_icon_color, c_color ), color_picker_alpha_flags );
					}

					ImGui::Checkbox( "glow##dropped weapons", &GET_VARIABLE( g_variables.m_dropped_weapons_glow, bool ) );
					if ( GET_VARIABLE( g_variables.m_dropped_weapons_glow, bool ) ) {
						ImGui::ColorEdit4( "glow visible##dropped weapons glow vis color", &GET_VARIABLE( g_variables.m_dropped_weapons_glow_vis_color, c_color ),
					                       color_picker_alpha_flags );
						ImGui::ColorEdit4( "glow invisible##dropped weapons glow invis color", &GET_VARIABLE( g_variables.m_dropped_weapons_glow_invis_color, c_color ),
					                       color_picker_alpha_flags );
					}
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "planted bomb", &GET_VARIABLE( g_variables.m_bomb_esp, bool ) );
		if ( GET_VARIABLE( g_variables.m_bomb_esp, bool ) ) {
			ImGui::OptionPopup(
				"planted bomb settings",
				[ & ]( ) {
					ImGui::Checkbox( "icon##bomb esp", &GET_VARIABLE( g_variables.m_bomb_esp_icon, bool ) );
					ImGui::Checkbox( "countdown##bomb esp", &GET_VARIABLE( g_variables.m_bomb_esp_timer, bool ) );

					ImGui::ColorEdit4( "ticking##bomb esp color", &GET_VARIABLE( g_variables.m_bomb_esp_color, c_color ), color_picker_alpha_flags );

					ImGui::ColorEdit4( "defuse in time##bomb esp defuse color", &GET_VARIABLE( g_variables.m_bomb_esp_defuse_color, c_color ), color_picker_alpha_flags );

					ImGui::ColorEdit4( "defuse too late##bomb esp fail color", &GET_VARIABLE( g_variables.m_bomb_esp_fail_color, c_color ), color_picker_alpha_flags );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "bomb timer bar", &GET_VARIABLE( g_variables.m_bomb_timer_bar, bool ) );
		if ( GET_VARIABLE( g_variables.m_bomb_timer_bar, bool ) ) {
			ImGui::OptionPopup(
				"bomb timer bar settings", [ & ]( ) { ImGui::SliderInt( "height##bomb timer bar", &GET_VARIABLE( g_variables.m_bomb_timer_bar_position, int ), 0, 1000, "%d px" ); },
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "thrown projectiles", &GET_VARIABLE( g_variables.m_thrown_objects, bool ) );
		if ( GET_VARIABLE( g_variables.m_thrown_objects, bool ) ) {
			ImGui::OptionPopup(
				"thrown projectiles settings",
				[ & ]( ) {
					ImGui::Checkbox( "thrown objects name", &GET_VARIABLE( g_variables.m_thrown_objects_name, bool ) );
					if ( GET_VARIABLE( g_variables.m_thrown_objects_name, bool ) ) {
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##thrown objects name color", &GET_VARIABLE( g_variables.m_thrown_objects_name_color, c_color ), color_picker_alpha_flags );
					}
					ImGui::Checkbox( "thrown objects icon", &GET_VARIABLE( g_variables.m_thrown_objects_icon, bool ) );
					if ( GET_VARIABLE( g_variables.m_thrown_objects_icon, bool ) ) {
						ImGui::SameLine( );
						ImGui::ColorEdit4( "##thrown objects icon color", &GET_VARIABLE( g_variables.m_thrown_objects_icon_color, c_color ), color_picker_alpha_flags );
					}
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "grenade path", &GET_VARIABLE( g_variables.m_grenade_path, bool ) );
		if ( GET_VARIABLE( g_variables.m_grenade_path, bool ) ) {
			ImGui::OptionPopup(
				"grenade path settings",
				[ & ]( ) {
					ImGui::ColorEdit4( "path##grenade path color", &GET_VARIABLE( g_variables.m_grenade_path_color, c_color ), color_picker_alpha_flags );
					ImGui::ColorEdit4( "bounce##grenade path bounce color", &GET_VARIABLE( g_variables.m_grenade_path_bounce_color, c_color ), color_picker_alpha_flags );
					ImGui::ColorEdit4( "detonation##grenade path detonate color", &GET_VARIABLE( g_variables.m_grenade_path_detonate_color, c_color ), color_picker_alpha_flags );

					ImGui::Checkbox( "effect radius##grenade path", &GET_VARIABLE( g_variables.m_grenade_path_radius, bool ) );

					ImGui::SliderFloat( "thickness##grenade path", &GET_VARIABLE( g_variables.m_grenade_path_thickness, float ), 1.f, 5.f, "%.1f px" );
				},
				ImVec2( 220.f, -1.f ) );
		}

		ImGui::Checkbox( "grenade trajectories", &GET_VARIABLE( g_variables.m_grenade_trajectories, bool ) );
		if ( GET_VARIABLE( g_variables.m_grenade_trajectories, bool ) ) {
			ImGui::SameLine( );
			ImGui::ColorEdit4( "##grenade trajectories color", &GET_VARIABLE( g_variables.m_grenade_trajectories_color, c_color ), color_picker_alpha_flags );
		}

		ImGui::Checkbox( "grenade proximity warning", &GET_VARIABLE( g_variables.m_grenade_warning, bool ) );
	}
	menu_group_end( );

	menu_columns_next( );

	if ( menu_group_begin( "chams" ) ) {
		ImGui::Checkbox( "enable enemy chams", &GET_VARIABLE( g_variables.m_chams_enable, bool ) );

		ImGui::BeginDisabled( !GET_VARIABLE( g_variables.m_chams_enable, bool ) );

		chams_dropdown( "visible material", GET_VARIABLE( g_variables.m_chams_visible_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_visible_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_visible_dark_colors, std::vector< c_color > ) );
		chams_dropdown( "occluded material", GET_VARIABLE( g_variables.m_chams_occluded_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_occluded_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_occluded_dark_colors, std::vector< c_color > ) );

		ImGui::Checkbox( "ragdolls##chams ragdolls", &GET_VARIABLE( g_variables.m_chams_ragdolls, bool ) );

		chams_dropdown( "backtrack material", GET_VARIABLE( g_variables.m_chams_backtrack_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_backtrack_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_backtrack_dark_colors, std::vector< c_color > ) );

		chams_dropdown( "shot material", GET_VARIABLE( g_variables.m_chams_shot_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_shot_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_shot_dark_colors, std::vector< c_color > ) );

		if ( has_layers( GET_VARIABLE( g_variables.m_chams_shot_layers, std::vector< int > ) ) ) {
			ImGui::SliderFloat( "shot duration", &GET_VARIABLE( g_variables.m_chams_shot_duration, float ), 0.2f, 10.f, "%.1f s", ImGuiSliderFlags_AlwaysClamp );
			ImGui::Checkbox( "shot xqz", &GET_VARIABLE( g_variables.m_chams_shot_xqz, bool ) );
		}

		chams_dropdown( "sound material", GET_VARIABLE( g_variables.m_chams_sound_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_sound_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_sound_dark_colors, std::vector< c_color > ) );

		if ( has_layers( GET_VARIABLE( g_variables.m_chams_sound_layers, std::vector< int > ) ) ) {
			ImGui::SliderFloat( "sound duration", &GET_VARIABLE( g_variables.m_chams_sound_duration, float ), 0.2f, 5.f, "%.1f s" );
			ImGui::Checkbox( "sound fade", &GET_VARIABLE( g_variables.m_chams_sound_fade, bool ) );

			ImGui::SliderFloat( "sound min volume##sound esp chams", &GET_VARIABLE( g_variables.m_sound_esp_min_volume, float ), 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
			ImGui::SliderFloat( "sound max distance##sound esp chams", &GET_VARIABLE( g_variables.m_sound_esp_max_distance, float ), 0.f, 6000.f, "%.0f u",
			                    ImGuiSliderFlags_AlwaysClamp );
		}

		ImGui::Checkbox( "backtrack xqz", &GET_VARIABLE( g_variables.m_chams_backtrack_xqz, bool ) );
		ImGui::Combo( "backtrack type", &GET_VARIABLE( g_variables.m_chams_backtrack_type, int ), "oldest record\0all records\0aimbot target record\0" );

		if ( GET_VARIABLE( g_variables.m_chams_backtrack_type, int ) == 1 )
			ImGui::SliderInt( "backtrack max ghosts", &GET_VARIABLE( g_variables.m_chams_backtrack_max_ghosts, int ), 2, 64 );

		ImGui::Checkbox( "backtrack tick gradient", &GET_VARIABLE( g_variables.m_chams_backtrack_gradient, bool ) );

		ImGui::EndDisabled( );

		ImGui::Checkbox( "enable local chams", &GET_VARIABLE( g_variables.m_chams_local_enable, bool ) );

		ImGui::BeginDisabled( !GET_VARIABLE( g_variables.m_chams_local_enable, bool ) );

		chams_dropdown( "weapon material", GET_VARIABLE( g_variables.m_chams_weapon_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_weapon_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_weapon_dark_colors, std::vector< c_color > ) );
		chams_dropdown( "gloves material", GET_VARIABLE( g_variables.m_chams_arms_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_arms_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_arms_dark_colors, std::vector< c_color > ) );
		chams_dropdown( "sleeve material", GET_VARIABLE( g_variables.m_chams_sleeve_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_sleeve_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_sleeve_dark_colors, std::vector< c_color > ) );
		chams_dropdown( "trail material", GET_VARIABLE( g_variables.m_chams_trail_layers, std::vector< int > ), GET_VARIABLE( g_variables.m_chams_trail_colors, std::vector< c_color > ), GET_VARIABLE( g_variables.m_chams_trail_dark_colors, std::vector< c_color > ) );

		if ( has_layers( GET_VARIABLE( g_variables.m_chams_trail_layers, std::vector< int > ) ) ) {
			ImGui::SliderFloat( "trail length", &GET_VARIABLE( g_variables.m_chams_trail_time, float ), 0.05f, 1.5f, "%.2f s", ImGuiSliderFlags_AlwaysClamp );
			ImGui::SliderInt( "trail ghosts", &GET_VARIABLE( g_variables.m_chams_trail_ghosts, int ), 1, 64, "%d", ImGuiSliderFlags_AlwaysClamp );
			ImGui::Checkbox( "trail gradient", &GET_VARIABLE( g_variables.m_chams_trail_gradient, bool ) );
		}

		ImGui::EndDisabled( );

		bool two_tone_used = false, glass_used = false;
		for ( const auto* layers :
		      { &GET_VARIABLE( g_variables.m_chams_visible_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_occluded_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_backtrack_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_shot_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_sound_layers, std::vector< int > ),
		        &GET_VARIABLE( g_variables.m_chams_weapon_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_arms_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_sleeve_layers, std::vector< int > ), &GET_VARIABLE( g_variables.m_chams_trail_layers, std::vector< int > ) } )
			for ( const int slot : *layers ) {
				two_tone_used |= slot == chams_material_two_tone;
				glass_used |= slot == chams_material_glass;
			}

		if ( two_tone_used ) {
			ImGui::SliderFloat( "two tone threshold", &GET_VARIABLE( g_variables.m_chams_two_tone_threshold, float ), 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
			ImGui::SliderFloat( "two tone edge", &GET_VARIABLE( g_variables.m_chams_two_tone_edge, float ), 0.f, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
		}

		if ( glass_used ) {
			ImGui::SliderFloat( "glass refraction", &GET_VARIABLE( g_variables.m_chams_glass_refract, float ), 0.f, 64.f, "%.1f", ImGuiSliderFlags_AlwaysClamp );
			ImGui::SliderFloat( "glass bump", &GET_VARIABLE( g_variables.m_chams_glass_bump, float ), 0.f, 3.f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
		}
	}
	menu_group_end( );

	menu_columns_end( );
}
