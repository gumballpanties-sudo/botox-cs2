#pragma once
#include "menu_internal.h"

inline float draw_esp_preview_window( const ImVec2& anchor, bool interactive )
{
	const ImVec2 body_size( 260.f, 400.f );
	const ImGuiStyle& style = ImGui::GetStyle( );
	const float padding = style.WindowPadding.x;
	const ImVec2 size( body_size.x + 2.f * padding, menu_band_height + body_size.y + 2.f * padding );
	ImGui::SetNextWindowPos( anchor, ImGuiCond_Always );
	ImGui::SetNextWindowSize( size, ImGuiCond_Always );

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
	                               ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
	                               ImGuiWindowFlags_NoSavedSettings | ( interactive ? 0 : ImGuiWindowFlags_NoInputs );
	if ( ImGui::Begin( "botox-esp-preview", nullptr, flags ) ) {
		ImDrawList* const list = ImGui::GetWindowDrawList( );
		const ImVec2 pos = ImGui::GetWindowPos( );
		const ImVec2 end( pos.x + size.x, pos.y + size.y );
		ImGui::PushClipRect( pos, end, false );
		list->AddRectFilled( pos, ImVec2( end.x, pos.y + menu_band_height ), ImGui::GetColorU32( ImGuiCol_MenuBand ),
		                     style.WindowRounding, ImDrawFlags_RoundCornersTop );
		RenderFadedGradientLine( list, ImVec2( pos.x, pos.y + menu_band_height - 1.f ), ImVec2( size.x, 1.f ),
		                         ImGui::GetColorU32( ImGuiCol_Accent ) );

		ImFont* const font = g_render.menu_font( true );
		const char* const title = "esp preview";
		const ImVec2 title_size = font->CalcTextSizeA( font->FontSize, FLT_MAX, 0.f, title );
		list->AddText( font, font->FontSize, ImVec2( pos.x + ( size.x - title_size.x ) * 0.5f,
		                                              pos.y + ( menu_band_height - title_size.y ) * 0.5f ),
		               ImGui::GetColorU32( ImGuiCol_Text ), title );

		const ImVec2 body( pos.x + padding, pos.y + menu_band_height + padding );
		const ImVec2 body_end( body.x + body_size.x, body.y + body_size.y );
		const float rounding = ImMax( style.WindowRounding - 2.f, 0.f );
		list->AddRectFilled( body, body_end, ImGui::GetColorU32( ImGuiCol_ChildBg ) | IM_COL32_A_MASK, rounding );
		const char* const status = "preview unavailable";
		const ImVec2 text_size = ImGui::CalcTextSize( status );
		list->AddText( ImVec2( body.x + ( body_size.x - text_size.x ) * 0.5f, body.y + ( body_size.y - text_size.y ) * 0.5f ),
		               ImGui::GetColorU32( ImGuiCol_TextDisabled ), status );
		list->AddRect( body, body_end, ImGui::GetColorU32( ImGuiCol_MenuOutline ), rounding );
		list->AddRect( pos, end, ImGui::GetColorU32( ImGuiCol_MenuWindowOutline ), style.WindowRounding );
		ImGui::PopClipRect( );
	}
	ImGui::End( );
	return size.x;
}
