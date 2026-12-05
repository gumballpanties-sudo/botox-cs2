#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../features.h"
#include "../../menu/menu_deps.h"

namespace n_indicators
{
	/* game thread only: local coloured hud chat line */
	void chat_print( const std::string& html, const std::string& plain );
	/* game thread: detections-styled line, gated by detections multi-combo ( type = e_detection_types ) */
	void print_detection( int type, const std::string& event );

	/* game thread builds it in on_paint ( + detections in on_create_move ), render thread copies it */
	struct snapshot_t {
		bool m_local = false, m_alive = false, m_on_ground = false, m_has_cmd = false;
		int m_tick       = 0;
		float m_speed    = 0.f;
		int m_velocity   = 0, m_last_velocity = 0, m_take_off_velocity = 0;
		float m_stamina  = 0.f, m_take_off_stamina = 0.f;
		bool m_pre_window = false; /* csgo take_off_time ( curtime + 2 s ) still ahead */
		unsigned m_takeoff_seq = 0;
		float m_velocity_modifier = 1.f;

		std::uint64_t m_buttons = 0;
		int m_mouse_dx          = 0;

		/* keybind lit state per label ( own physics detections ), fired = performed count, -1 = no physical detect */
		bool m_success[ label_max ]{ };
		bool m_predicted[ label_max ]{ };
		int m_fired[ label_max ]{ };
		float m_eb_at = -1.f;

		float m_units = 0.f, m_units_vert = 0.f, m_units_time = -1.f;
	};

	float real_now( );
	void publish( snapshot_t&& snap );
	snapshot_t snapshot( );

	/* indicators_draw.cpp, render thread */
	void draw( ImDrawList* list, const snapshot_t& snap );
	void release_textures( );
	void dbg( const char* fmt, ... );
}
