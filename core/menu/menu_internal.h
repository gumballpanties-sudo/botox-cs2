#pragma once
#include "menu.h"
#include "menu_deps.h"

#include <shellapi.h> /* ShellExecuteA: sound_file_combo "open folder" */

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <vector>

constexpr int color_picker_alpha_flags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_NoOptions |
                                         ImGuiColorEditFlags_InputRGB | ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoTooltip |
                                         ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_NoBorder;

constexpr int color_picker_no_alpha_flags = ImGuiColorEditFlags_NoOptions | ImGuiColorEditFlags_InputRGB | ImGuiColorEditFlags_NoInputs |
                                            ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_PickerHueBar |
                                            ImGuiColorEditFlags_NoBorder;

void modulation_row( const char* label, const std::uint32_t enable_variable, const std::uint32_t color_variable,
                     const std::uint32_t brightness_variable );
void draw_color_correction_curves( );
void reset_color_correction( );
void save_popup( const char* str_id, bool& open, const ImVec2& window_size, const std::function< void( ) >& fn );
/* box + x per row, "+ add" under ( menu_tab_settings.cpp ), rows_var = 16 string vector */
void name_entry_list( const char* id, const std::uint32_t rows_var, const std::uint32_t count_var, const char* add_label );
/* render thread, every frame: lands a finished image box pick even when its box is hidden */
void image_pick_apply( );
/* text box + browse button ( menu_tab_settings.cpp ). upload = local file goes to freeimage.host, box gets the url (discord).
   value must outlive the pick ( a config var, never a temp ) */
void image_path_input( const char* label, const char* hint, std::string& value, bool upload );

inline void text_buffer_sync( const char* widget_id, std::string& var, char* buffer, const std::size_t buffer_size, const char* hint = nullptr )
{
	const bool changed = hint ? ImGui::InputTextWithHint( widget_id, hint, buffer, buffer_size ) : ImGui::InputText( widget_id, buffer, buffer_size );
	if ( changed )
		var = buffer;
	else if ( !ImGui::IsItemActive( ) && var != buffer ) {
		std::size_t len = var.size( ) < buffer_size - 1 ? var.size( ) : buffer_size - 1;
		/* cut on a glyph edge: half a utf-8 char comes back as U+FFFD on the next edit */
		while ( len > 0 && len < var.size( ) && ( static_cast< unsigned char >( var[ len ] ) & 0xC0 ) == 0x80 )
			--len;
		std::memcpy( buffer, var.c_str( ), len );
		buffer[ len ] = '\0';
	}
}

/* custom sound pick: lists *.wav in C:\botox-cs2\sounds ( play_trick_sound looks there first ), rescanned while open */
inline void sound_file_combo( const char* widget_id, std::string& var )
{
	if ( !ImGui::BeginCombo( widget_id, var.empty( ) ? "drop .wav in C:\\botox-cs2\\sounds" : var.c_str( ) ) )
		return;
	const std::filesystem::path dir = "C:\\botox-cs2\\sounds";
	std::error_code             ec;
	std::filesystem::create_directories( dir, ec );
	bool any = false;
	for ( const auto& e : std::filesystem::directory_iterator( dir, ec ) ) {
		if ( !e.is_regular_file( ec ) || _wcsicmp( e.path( ).extension( ).c_str( ), L".wav" ) )
			continue;
		any                    = true;
		/* utf-8: .string( ) throws / mangles non-ansi names */
		const std::u8string u8   = e.path( ).filename( ).u8string( );
		const std::string name   = std::string( u8.begin( ), u8.end( ) );
		if ( ImGui::Selectable( name.c_str( ), var == name ) )
			var = name;
	}
	if ( !any )
		ImGui::TextDisabled( "no .wav files" );
	if ( ImGui::Selectable( "open folder" ) )
		ShellExecuteA( nullptr, "open", dir.string( ).c_str( ), nullptr, nullptr, SW_SHOWNORMAL );
	ImGui::EndCombo( );
}

/* id 3 money = money_collect_01.wav, never shipped in C:\botox-cs2\sounds ( silent ): hidden, stale id snaps to arena switch */
inline void detection_sound_combo( const char* label, int& var )
{
	static constexpr int k_ids[]       = { 0, 1, 2, 4, 5, 6, 7, 8 };
	static const char* const k_names[] = { "none", "arena switch", "button", "beep", "custom", "bell", "blip", "power switch" };
	int shown                          = 1;
	for ( int i = 0; i < IM_ARRAYSIZE( k_ids ); i++ )
		if ( k_ids[ i ] == var )
			shown = i;
	ImGui::Combo( label, &shown, k_names, IM_ARRAYSIZE( k_names ) );
	var = k_ids[ shown ];
}

/* safe mode: greyed + shown off, feature code skips it too */
inline void safe_checkbox( const char* label, bool* v )
{
	const bool safe = GET_VARIABLE( g_variables.m_safe_mode, bool );
	bool off        = false;

	ImGui::BeginDisabled( safe );
	ImGui::Checkbox( label, safe ? &off : v );
	ImGui::EndDisabled( );

	if ( safe && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
		ImGui::SetTooltip( "safe mode enabled" );
}

struct menu_style_t {
	const char* m_name;
	ImU32 m_window, m_band, m_child, m_frame, m_outline, m_window_outline, m_popup, m_text, m_text_dim;
	float m_window_rounding, m_frame_rounding, m_popup_rounding;
	int m_font, m_font_bold;
	bool m_gamesense; /* skeet chrome: layered border, gradient bar, icon tab strip */
	bool m_primordial; /* primordial chrome: black 180 outer line, solid accent line, scrollbar colours */
	bool m_clarity;    /* clarity scrollbar: grab 31, no track */
	bool m_aventum;    /* aventum chrome: 1 px accent -> 22 gradient ring + 33 @ .5 outline outside the window */
};

extern const menu_style_t k_menu_styles[ ];
extern const int k_menu_style_count;

/* page = two scrolling columns of groups; group = header child sized to last frame's content */
void menu_columns_begin( );
void menu_columns_next( );
void menu_columns_end( );
bool menu_group_begin( const char* name );
void menu_group_end( );
