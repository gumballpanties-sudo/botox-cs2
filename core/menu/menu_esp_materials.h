#pragma once
#include "menu_internal.h"

namespace esp_ui
{
	inline constexpr const char* material_names[] = {
		"original", "flat", "shaded", "wireframe", "glow", "metallic", "pearlescent", "ambient", "gold", "damascus", "crystal", "wet",
		"lsd", "two tone", "fresnel", "lava", "pearl", "bubble", "neon", "network", "soap", "aurora", "aquarium", "sky", "grid", "glass"
	};
	inline constexpr int chams_material_two_tone = 13;
	inline constexpr int chams_material_glass    = 25;

	inline bool has_layers( const std::vector< int >& slots )
	{
		return std::any_of( slots.begin( ), slots.end( ), []( int id ) { return id >= 0 && id < IM_ARRAYSIZE( material_names ); } );
	}

	inline void chams_dropdown( const char* label, std::vector< int >& slots, std::vector< c_color >& colors, std::vector< c_color >& darks )
	{
		const int capacity = static_cast< int >( std::min( { slots.size( ), colors.size( ), darks.size( ) } ) );
		int used = 0;
		std::string preview;
		while ( used < capacity && slots[ used ] >= 0 && slots[ used ] < IM_ARRAYSIZE( material_names ) ) {
			if ( used )
				preview += ", ";
			preview += material_names[ slots[ used++ ] ];
		}

		if ( !ImGui::BeginCombo( label, used ? preview.c_str( ) : "none" ) )
			return;

		ImGui::PushID( label );
		for ( int material = 0; material < IM_ARRAYSIZE( material_names ); ++material ) {
			const auto found = std::find( slots.begin( ), slots.begin( ) + used, material );
			const int slot = static_cast< int >( found - slots.begin( ) );
			const bool selected = slot < used;
			const char* name = material_names[ material ];
			char text[ 64 ];
			if ( selected )
				std::snprintf( text, sizeof( text ), "%d. %s###layer", slot + 1, name );
			else
				std::snprintf( text, sizeof( text ), "%s###layer", name );

			ImGui::PushID( material );
			const bool toggled = ImGui::Selectable( text, selected, ImGuiSelectableFlags_DontClosePopups | ImGuiSelectableFlags_AllowItemOverlap );
			ImGui::SetItemAllowOverlap( );
			if ( selected ) {
				const ImVec2 next_position = ImGui::GetCursorPos( );
				const bool two_tone = material == chams_material_two_tone;
				ImGui::SameLine( );
				ImGui::ColorEdit4( "##chams color", &colors[ slot ], color_picker_alpha_flags, two_tone ? 1 : 0 );
				if ( two_tone ) {
					ImGui::SameLine( );
					ImGui::ColorEdit4( "##chams dark color", &darks[ slot ], color_picker_alpha_flags, 0 );
				}
				ImGui::SetCursorPos( next_position );
			}
			ImGui::PopID( );

			if ( !toggled )
				continue;
			if ( selected ) {
				for ( int i = slot + 1; i < used; ++i ) {
					slots[ i - 1 ] = slots[ i ];
					colors[ i - 1 ] = colors[ i ];
					darks[ i - 1 ] = darks[ i ];
				}
				slots[ used - 1 ] = -1;
			} else if ( used < capacity ) {
				slots[ used ] = material;
				colors[ used ] = c_color( 255, 255, 255, 255 );
				darks[ used ] = c_color( 0, 0, 0, 255 );
			}
			break;
		}
		ImGui::PopID( );
		ImGui::EndCombo( );
	}
}
