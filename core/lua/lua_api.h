#pragma once

#include <string>

#include "../../ext/lua/lauxlib.h"
#include "../../ext/lua/lua.h"
#include "../../ext/lua/lualib.h"

#include "lua.h"

/* lua is built as c++ (ext/lua/lua_unity.cpp): include lua.h directly, never lua.hpp (extern "C" = link errors) */
namespace n_lua_api
{
	/* set only while the matching callback runs, null after: a kept cmd / event errors instead of dangling */
	inline c_user_cmd* s_cmd        = nullptr;
	inline bool* s_send_packet      = nullptr;
	inline game_event_t* s_event    = nullptr;
	inline bool s_in_paint          = false;
	inline n_lua::draw_model_t* s_draw = nullptr;
	inline unsigned int s_draw_serial  = 0;

	void open( lua_State* L );
	int traceback( lua_State* L );
	/* game console ( tier0 Msg ) + debug console */
	void console_msg( const std::string& text );

	/* cs2 IGameEvent::GetName, "" when it faults */
	const char* event_name( game_event_t* event );

	void push_cmd( lua_State* L );
	void push_event( lua_State* L );
	void push_draw( lua_State* L );

	/* paint queue: begin clears the game thread queue, end swaps it to the render thread, render draws the swapped one */
	void begin_paint( );
	void end_paint( );
	void clear_paint( );
	void render( ImDrawList* list );

	inline n_lua::script_t* script_of( lua_State* L )
	{
		return *static_cast< n_lua::script_t** >( lua_getextraspace( L ) );
	}
}
