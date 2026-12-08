#include "menu_esp_materials.h"
#include "menu_internal.h"

/* visual port 12-07 unit items ( n_vp_items ). menu_vp_items: rows in the esp "items" group; menu_vp_items_dropped: inside the
   dropped weapons popup; menu_vp_items_preview: under the "esp preview" checkbox */
namespace
{
	constexpr const char* k_groups = "pistol\0smg\0rifle\0shotgun\0sniper\0utility\0";
	int g_group                    = 0;

	struct group_ids_t {
		std::uint32_t esp, display, max_distance, text_color, icon_color, glow, glow_color, chams;
		std::uint32_t layers, colors, darks, occ_layers, occ_colors, occ_darks;
	};

#define VP_GROUP( g )                                                                                                                                      \
	{ g_variables.m_vp_items_group_esp_##g, g_variables.m_vp_items_group_esp_##g##_display, g_variables.m_vp_items_group_esp_##g##_max_distance,           \
	  g_variables.m_vp_items_group_esp_##g##_text_color, g_variables.m_vp_items_group_esp_##g##_icon_color, g_variables.m_vp_items_group_glow_##g,         \
	  g_variables.m_vp_items_group_glow_##g##_color, g_variables.m_vp_items_group_chams_##g, g_variables.m_vp_items_group_chams_##g##_layers,             \
	  g_variables.m_vp_items_group_chams_##g##_colors, g_variables.m_vp_items_group_chams_##g##_dark_colors,                                              \
	  g_variables.m_vp_items_group_chams_##g##_occluded_layers, g_variables.m_vp_items_group_chams_##g##_occluded_colors,                                 \
	  g_variables.m_vp_items_group_chams_##g##_occluded_dark_colors }

	const group_ids_t& ids( )
	{
		static const group_ids_t v[ 6 ] = { VP_GROUP( pistol ), VP_GROUP( smg ), VP_GROUP( rifle ), VP_GROUP( shotgun ), VP_GROUP( sniper ), VP_GROUP( utility ) };
		return v[ std::clamp( g_group, 0, 5 ) ];
	}
#undef VP_GROUP
}

void menu_vp_items( )
{
	ImGui::Checkbox( "item esp##vp items", &GET_VARIABLE( g_variables.m_vp_items_group_esp, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_group_esp, bool ) ) {
		ImGui::OptionPopup(
			"item esp settings##vp items",
			[ & ]( ) {
				ImGui::Combo( "group##vp items esp", &g_group, k_groups );
				const group_ids_t& g = ids( );
				ImGui::Checkbox( "enabled##vp items esp group", &GET_VARIABLE( g.esp, bool ) );
				ImGui::Combo( "display##vp items esp", &GET_VARIABLE( g.display, int ), "text\0icon\0text + icon\0" );
				ImGui::SliderFloat( "max dist##vp items esp", &GET_VARIABLE( g.max_distance, float ), 1.f, 200.f, "%.0fm" );
				ImGui::ColorEdit4( "text color##vp items esp", &GET_VARIABLE( g.text_color, c_color ), color_picker_alpha_flags );
				ImGui::ColorEdit4( "icon color##vp items esp", &GET_VARIABLE( g.icon_color, c_color ), color_picker_alpha_flags );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "item chams##vp items", &GET_VARIABLE( g_variables.m_vp_items_group_chams, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_group_chams, bool ) ) {
		ImGui::OptionPopup(
			"item chams settings##vp items",
			[ & ]( ) {
				ImGui::Combo( "group##vp items chams", &g_group, k_groups );
				const group_ids_t& g = ids( );
				ImGui::Checkbox( "enabled##vp items chams group", &GET_VARIABLE( g.chams, bool ) );
				esp_ui::chams_dropdown( "material##vp items chams", GET_VARIABLE( g.layers, std::vector< int > ), GET_VARIABLE( g.colors, std::vector< c_color > ),
				                        GET_VARIABLE( g.darks, std::vector< c_color > ) );
				esp_ui::chams_dropdown( "occluded material##vp items chams", GET_VARIABLE( g.occ_layers, std::vector< int > ),
				                        GET_VARIABLE( g.occ_colors, std::vector< c_color > ), GET_VARIABLE( g.occ_darks, std::vector< c_color > ) );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "item glow##vp items", &GET_VARIABLE( g_variables.m_vp_items_group_glow, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_group_glow, bool ) ) {
		ImGui::OptionPopup(
			"item glow settings##vp items",
			[ & ]( ) {
				ImGui::Combo( "group##vp items glow", &g_group, k_groups );
				const group_ids_t& g = ids( );
				ImGui::Checkbox( "enabled##vp items glow group", &GET_VARIABLE( g.glow, bool ) );
				ImGui::ColorEdit4( "color##vp items glow", &GET_VARIABLE( g.glow_color, c_color ), color_picker_alpha_flags );
			},
			ImVec2( 220.f, -1.f ) );
	}

	ImGui::Checkbox( "bomb timer##vp items", &GET_VARIABLE( g_variables.m_vp_items_bomb_panel, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_bomb_panel, bool ) ) {
		ImGui::OptionPopup(
			"bomb timer settings##vp items",
			[ & ]( ) {
				ImGui::ColorEdit4( "bomb safe color##vp items", &GET_VARIABLE( g_variables.m_vp_items_bomb_safe_color, c_color ), color_picker_alpha_flags );
				ImGui::ColorEdit4( "bomb lethal color##vp items", &GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_color, c_color ), color_picker_alpha_flags );
				ImGui::Checkbox( "bomb lethal warning##vp items", &GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_warning, bool ) );
				if ( GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_warning, bool ) )
					ImGui::ColorEdit4( "warning color##vp items", &GET_VARIABLE( g_variables.m_vp_items_bomb_lethal_warning_color, c_color ), color_picker_alpha_flags );
			},
			ImVec2( 220.f, -1.f ) );
	}
}

void menu_vp_items_dropped( )
{
	ImGui::Checkbox( "visible only##dropped weapons", &GET_VARIABLE( g_variables.m_vp_items_visible_only, bool ) );
	const int distance = GET_VARIABLE( g_variables.m_vp_items_render_distance, int );
	ImGui::SliderInt( "render distance##dropped weapons", &GET_VARIABLE( g_variables.m_vp_items_render_distance, int ), 0, 8192, distance == 0 ? "unlimited" : "%d u" );

	ImGui::Checkbox( "ammo bar##dropped weapons", &GET_VARIABLE( g_variables.m_vp_items_ammo_bar, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_ammo_bar, bool ) ) {
		ImGui::Combo( "position##dropped weapons ammo bar", &GET_VARIABLE( g_variables.m_vp_items_ammo_bar_position, int ), "bottom\0top\0left\0right\0" );
		ImGui::ColorEdit4( "color##dropped weapons ammo bar", &GET_VARIABLE( g_variables.m_vp_items_ammo_bar_color, c_color ), color_picker_alpha_flags );
		ImGui::ColorEdit4( "outline color##dropped weapons ammo bar", &GET_VARIABLE( g_variables.m_vp_items_ammo_bar_outline_color, c_color ), color_picker_alpha_flags );
	}

	ImGui::Checkbox( "ammo text##dropped weapons", &GET_VARIABLE( g_variables.m_vp_items_ammo_text, bool ) );
	if ( GET_VARIABLE( g_variables.m_vp_items_ammo_text, bool ) ) {
		ImGui::SameLine( );
		ImGui::ColorEdit4( "##dropped weapons ammo text color", &GET_VARIABLE( g_variables.m_vp_items_ammo_text_color, c_color ), color_picker_alpha_flags );
	}
}

void menu_vp_items_preview( )
{
	if ( !GET_VARIABLE( g_variables.m_players_preview, bool ) )
		return;
	ImGui::OptionPopup(
		"esp preview settings##vp items",
		[ & ]( ) {
			ImGui::SliderInt( "health##vp items preview", &GET_VARIABLE( g_variables.m_vp_items_preview_health, int ), 1, 100 );
			ImGui::SliderInt( "ammo##vp items preview", &GET_VARIABLE( g_variables.m_vp_items_preview_ammo, int ), 0, 30 );
			ImGui::SliderInt( "max ammo##vp items preview", &GET_VARIABLE( g_variables.m_vp_items_preview_max_ammo, int ), 1, 100 );
			ImGui::Combo( "background##vp items preview", &GET_VARIABLE( g_variables.m_vp_items_preview_background, int ), "dark\0transparent\0checkerboard\0" );
		},
		ImVec2( 220.f, -1.f ) );
}
