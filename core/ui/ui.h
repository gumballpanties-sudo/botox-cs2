#pragma once

#include "../renderer/renderer.h"
#include "../menu/menu.h"

class UI {
public:
	/* Present, inside the imgui frame: botox menu ( n_menu::impl_t::on_end_scene ) */
	static void Setup( );
	/* hooks read this as "menu open": block game mouse / keyboard */
	static inline bool& Toggled = g_menu.m_opened;
};
