#include "../practice/practice.h"
#include "misc.h"
#include "team_damage.h"

#include <algorithm>
#include <cfloat>
#include <format>
#include <vector>

/* route calc / recorder panel look: panel_chrome title band, grey label left, value right */
void n_misc_impl::team_damage_render( )
{
	if ( !GET_VARIABLE( g_variables.m_team_damage_popup, bool ) )
		return;

	const auto data = team_damage::read_snapshot( );

	ImFont* font = g_render.m_fonts[ e_font_names::font_name_verdana_11 ];
	ImFont* bold = g_render.m_fonts[ e_font_names::font_name_verdana_bd_11 ];
	if ( !font )
		return;

	constexpr const char* title = "team damage";
	constexpr float band = 25.f, pad = 8.f;
	constexpr ImU32 grey = IM_COL32( 161, 161, 161, 255 ), amber = IM_COL32( 255, 200, 90, 255 ), red = IM_COL32( 255, 100, 100, 255 );
	const ImU32 level = data.total > data.limits.warn ? red : ( data.total > data.limits.kick / 2 ? amber : IM_COL32_WHITE );
	const int left    = std::max( 0, data.limits.kick - data.total );

	struct row_t {
		std::string label, value;
		ImU32 color;
	};
	std::vector< row_t > rows;
	rows.push_back( { "damage", std::format( "{}/{}", data.total, data.limits.kick ), level } );
	rows.push_back( { "kills", std::format( "{}/{}", data.kills, team_damage::kill_limit ), data.kills >= team_damage::kill_limit - 1 ? red : IM_COL32_WHITE } );
	for ( const auto& victim : data.victims )
		rows.push_back( { victim.name, victim.kills ? std::format( "{} ({} tk)", victim.damage, victim.kills ) : std::to_string( victim.damage ), IM_COL32_WHITE } );

	if ( data.in_game && GET_VARIABLE( g_variables.m_team_damage_warning, bool ) ) {
		switch ( data.warning ) {
		case team_damage::Warning::spawn:
			rows.push_back( { std::format( "first {:.0f}s", data.limits.spawn_seconds ), std::format( "{}/{}", data.round_damage, data.limits.spawn_damage ), red } );
			break;
		case team_damage::Warning::danger: rows.push_back( { "kick in", std::format( "{} left", left ), red } ); break;
		case team_damage::Warning::recent: rows.push_back( { "last hit", std::format( "+{}  {} left", data.last_hit_damage, left ), amber } ); break;
		case team_damage::Warning::none: break;
		}
	}

	const auto text_w = [ font ]( const std::string& text ) { return font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, text.c_str( ) ).x; };
	const float row_h = font->FontSize + 2.f;
	float width       = bold ? bold->CalcTextSizeA( bold->FontSize, FLT_MAX, 0.f, title ).x + 40.f : 0.f;
	for ( const auto& row : rows )
		width = std::max( width, text_w( row.label ) + 22.f + text_w( row.value ) + pad * 2.f );

	const ImVec2 screen = ImGui::GetIO( ).DisplaySize;
	ImGui::SetNextWindowPos( { screen.x - width - 20.f, screen.y * 0.3f }, ImGuiCond_FirstUseEver );
	ImGui::SetNextWindowSize( { width, band + pad + row_h * rows.size( ) }, ImGuiCond_Always );
	int flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoFocusOnAppearing;
	if ( !g_menu.m_opened )
		flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
	ImGui::Begin( "botox-team-damage", nullptr, flags );
	n_practice::panel_chrome( title );

	ImGuiWindow* window = ImGui::GetCurrentWindow( );
	float y = window->Pos.y + band + 2.f;
	for ( const auto& row : rows ) {
		const ImVec4 clip( window->Pos.x + pad, y, window->Pos.x + window->Size.x - pad - text_w( row.value ) - 8.f, y + row_h );
		window->DrawList->AddText( font, font->FontSize, { window->Pos.x + pad, y }, grey, row.label.c_str( ), nullptr, 0.f, &clip );
		window->DrawList->AddText( font, font->FontSize, { window->Pos.x + window->Size.x - pad - text_w( row.value ), y }, row.color, row.value.c_str( ) );
		y += row_h;
	}
	ImGui::End( );
}
