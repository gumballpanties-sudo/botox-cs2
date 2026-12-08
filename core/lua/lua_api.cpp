#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <any>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <d3d11.h>
#include <wincodec.h>
#pragma comment( lib, "windowscodecs.lib" )
#pragma comment( lib, "ole32.lib" )

#include "../../valve/functions/functions.h"
#include "../../valve/functions/trace_manager.h"
#include "../../valve/structs/c_user_cmd.h"
#include "../../valve/structs/c_csgo_input.h"
#include "../../valve/math/math.h"
#include "../../valve/globals.h"
#include "../../ext/imgui/imgui.h"

ImVec2 botox_client_scale( ); // render.cpp: backbuffer px per window client px

#if __has_include( "../menu/menu.h" )
#include "../menu/menu.h"
#define LUA_MENU_OPEN ( g_menu.m_opened )
#else
#include "../ui/ui.h"
#define LUA_MENU_OPEN ( UI::Toggled )
#endif

#if __has_include( "../config/config.h" ) && __has_include( "../config/c_color.h" ) && __has_include( "../config/font_setting_t.h" )
#include "../config/config.h"
#include "../config/c_color.h"
#include "../config/font_setting_t.h"
#define LUA_HAS_CONFIG 1
#endif

#include "lua_api.h"
#include "lua_image.h"

using n_lua::element_t;
using n_lua::script_t;
using word_t = std::uintptr_t;

namespace
{
	constexpr const char* k_element_meta = "botox.element";
	constexpr const char* k_entity_meta  = "botox.entity";
	constexpr const char* k_cmd_meta     = "botox.cmd";
	constexpr const char* k_event_meta   = "botox.event";
	constexpr const char* k_model_meta   = "botox.model";
	constexpr const char* k_image_meta   = "botox.image";

	constexpr float k_move_scale = 450.f;
	constexpr int k_max_clients  = 64;

	struct element_ref_t {
		int m_index;
	};

	struct entity_ref_t {
		int m_index;
	};

	/* ---- seh: plain functions, no c++ objects, so __try is legal under /EHsc ---- */

	bool seh_copy( void* destination, const void* source, const std::size_t size )
	{
		__try {
			std::memcpy( destination, source, size );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_run( void ( *fn )( void* ), void* context )
	{
		__try {
			fn( context );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	int seh_strlen( const char* text, const int max )
	{
		__try {
			int length = 0;
			while ( length < max && text[ length ] )
				length++;
			return length;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return -1;
		}
	}

	bool seh_write( void* destination, const void* source, const std::size_t size )
	{
		if ( seh_copy( destination, source, size ) )
			return true;

		DWORD old_protect = 0;
		if ( !VirtualProtect( destination, size, PAGE_EXECUTE_READWRITE, &old_protect ) )
			return false;

		const bool ok = seh_copy( destination, source, size );
		VirtualProtect( destination, size, old_protect, &old_protect );
		FlushInstructionCache( GetCurrentProcess( ), destination, size );
		return ok;
	}

	/* x64 has one calling convention: every mem.call convention passes the args in order, floats do not go through */
	template< std::size_t >
	using word_n = word_t;

	template< std::size_t... I >
	word_t call_n( const word_t fn, const word_t* a, std::index_sequence< I... > )
	{
		return reinterpret_cast< word_t ( * )( word_n< I >... ) >( fn )( a[ I ]... );
	}

	using invoker_t = word_t ( * )( word_t, const word_t* );

	template< std::size_t count >
	word_t invoke( const word_t fn, const word_t* a )
	{
		return call_n( fn, a, std::make_index_sequence< count >{ } );
	}

	constexpr std::size_t k_max_call_args = 14;

	template< std::size_t... N >
	constexpr std::array< invoker_t, sizeof...( N ) > invoker_row( std::index_sequence< N... > )
	{
		return { &invoke< N >... };
	}

	const std::array< invoker_t, k_max_call_args + 1 > k_invokers = invoker_row( std::make_index_sequence< k_max_call_args + 1 >{ } );

	bool seh_invoke( invoker_t invoker, word_t fn, const word_t* args, word_t* out )
	{
		__try {
			*out = invoker( fn, args );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* ---- stubs: no cs2 equivalent ( or out of scope ), nil + one console line per name ---- */

	void warn_once( const std::string& name )
	{
		static std::unordered_set< std::string > s_warned;
		if ( s_warned.insert( name ).second )
			n_lua_api::console_msg( "lua: " + name + " unsupported on cs2" );
	}

	int l_stub( lua_State* L )
	{
		warn_once( lua_tostring( L, lua_upvalueindex( 1 ) ) );
		lua_pushnil( L );
		return 1;
	}

	/* table at -1 */
	void set_stubs( lua_State* L, const char* prefix, const char* const* names )
	{
		for ( ; names && *names; ++names ) {
			lua_pushstring( L, ( std::string( prefix ) + *names ).c_str( ) );
			lua_pushcclosure( L, l_stub, 1 );
			lua_setfield( L, -2, *names );
		}
	}

	/* ---- helpers ---- */

	word_t check_address( lua_State* L, const int index )
	{
		return static_cast< word_t >( luaL_checkinteger( L, index ) );
	}

	void push_address( lua_State* L, const void* pointer )
	{
		if ( pointer )
			lua_pushinteger( L, static_cast< lua_Integer >( reinterpret_cast< word_t >( pointer ) ) );
		else
			lua_pushnil( L );
	}

	float check_float( lua_State* L, const int index )
	{
		return static_cast< float >( luaL_checknumber( L, index ) );
	}

	float opt_float( lua_State* L, const int index, const float fallback )
	{
		return static_cast< float >( luaL_optnumber( L, index, fallback ) );
	}

	unsigned int opt_color( lua_State* L, const int index )
	{
		return static_cast< unsigned int >( luaL_optinteger( L, index, 0xFFFFFFFF ) );
	}

	void push_vector( lua_State* L, const Vector3D& vector )
	{
		lua_pushnumber( L, vector.x );
		lua_pushnumber( L, vector.y );
		lua_pushnumber( L, vector.z );
	}

	Vector3D check_vector( lua_State* L, const int index )
	{
		Vector3D vector;
		vector.x = check_float( L, index );
		vector.y = check_float( L, index + 1 );
		vector.z = check_float( L, index + 2 );
		return vector;
	}

	void set_field( lua_State* L, const char* key, const lua_Number value )
	{
		lua_pushnumber( L, value );
		lua_setfield( L, -2, key );
	}

	void set_field( lua_State* L, const char* key, const lua_Integer value )
	{
		lua_pushinteger( L, value );
		lua_setfield( L, -2, key );
	}

	void set_field( lua_State* L, const char* key, const char* value )
	{
		lua_pushstring( L, value );
		lua_setfield( L, -2, key );
	}

	void set_bool( lua_State* L, const char* key, const bool value )
	{
		lua_pushboolean( L, value );
		lua_setfield( L, -2, key );
	}

	void add_table( lua_State* L, const char* name, const luaL_Reg* functions, const char* const* stubs = nullptr )
	{
		lua_newtable( L );
		luaL_setfuncs( L, functions, 0 );
		set_stubs( L, ( std::string( name ) + "." ).c_str( ), stubs );
		lua_setglobal( L, name );
	}

	/* ---- schema: own copy of client / engine2 class -> field -> offset ( SchemaManager::GetOffset inserts on a miss ) ---- */

	std::uint32_t schema_offset( const char* class_name, const char* field )
	{
		static std::unordered_map< std::string, std::unordered_map< std::string, std::uint32_t > > s_classes;
		static bool s_built = false;

		if ( !s_built && Interfaces::pSchemaSystem ) {
			s_built = true;
			for ( const char* module : { "client.dll", "engine2.dll" } ) {
				CSchemaSystemTypeScope* scope = Interfaces::pSchemaSystem->FindTypeScopeForModule( module );
				if ( !scope || !scope->pDeclaredClasses )
					continue;

				for ( int i = 0; i < scope->uNumDeclaredClasses; i++ ) {
					CSchemaDeclaredClass* declared = scope->pDeclaredClasses[ i ].pDeclaredClass;
					if ( !declared || !declared->pClass || !declared->pClass->szName )
						continue;

					CSchemaClassBinding* binding = declared->pClass;
					auto& fields                 = s_classes[ binding->szName ];
					for ( int f = 0; f < binding->uNumFields; f++ )
						if ( binding->pFields[ f ].szName )
							fields[ binding->pFields[ f ].szName ] = binding->pFields[ f ].uOffset;
				}
			}
		}

		const auto it = s_classes.find( class_name );
		if ( it == s_classes.end( ) )
			return 0;
		const auto found = it->second.find( field );
		return found == it->second.end( ) ? 0 : found->second;
	}

	/* "Class->m_field" */
	std::uint32_t netvar_offset( const char* name )
	{
		const char* split = std::strstr( name, "->" );
		if ( !split )
			return 0;
		return schema_offset( std::string( name, split ).c_str( ), split + 2 );
	}

	template< class T >
	T read( const void* base, const std::uint32_t offset, const T fallback = T{ } )
	{
		T value{ };
		if ( !base || !offset || !seh_copy( &value, static_cast< const char* >( base ) + offset, sizeof( T ) ) )
			return fallback;
		return value;
	}

#define LUA_OFFSET( name, class_name, field ) static const std::uint32_t name = schema_offset( class_name, field )

	/* ---- entities: userdata keeps the index, every call re-resolves it ---- */

	const char* class_of( C_BaseEntity* entity )
	{
		CSchemaClassBinding* binding = entity ? entity->GetSchemaClassBinding( ) : nullptr;
		return binding && binding->szName ? binding->szName : "";
	}

	bool is_pawn( C_BaseEntity* entity )
	{
		return entity && std::strcmp( class_of( entity ), "C_CSPlayerPawn" ) == 0;
	}

	bool is_controller( C_BaseEntity* entity )
	{
		return entity && std::strcmp( class_of( entity ), "CCSPlayerController" ) == 0;
	}

	C_BaseEntity* from_handle( const std::uint32_t handle )
	{
		return EntitySystem::GetEntityByHandle( C_BaseHandle( handle ) );
	}

	/* controller -> its pawn, anything else as is: physical getters work on either */
	C_BaseEntity* pawn_of( C_BaseEntity* entity )
	{
		LUA_OFFSET( o_pawn, "CBasePlayerController", "m_hPawn" );
		if ( !is_controller( entity ) )
			return entity;
		return from_handle( read< std::uint32_t >( entity, o_pawn, 0xFFFFFFFFu ) );
	}

	C_BaseEntity* controller_of( C_BaseEntity* entity )
	{
		LUA_OFFSET( o_controller, "C_BasePlayerPawn", "m_hController" );
		if ( is_controller( entity ) )
			return entity;
		if ( !is_pawn( entity ) )
			return nullptr;
		return from_handle( read< std::uint32_t >( entity, o_controller, 0xFFFFFFFFu ) );
	}

	bool in_game( )
	{
		return Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( );
	}

	C_BaseEntity* local_player( )
	{
		return in_game( ) ? C_CSPlayerPawn::GetLocalPlayer( ) : nullptr;
	}

	CCSPlayerController* local_controller( )
	{
		return in_game( ) ? CCSPlayerController::GetLocalPlayer( ) : nullptr;
	}

	int health_of( C_BaseEntity* body )
	{
		LUA_OFFSET( o_health, "C_BaseEntity", "m_iHealth" );
		return read< std::int32_t >( body, o_health );
	}

	bool alive( C_BaseEntity* body )
	{
		LUA_OFFSET( o_life, "C_BaseEntity", "m_lifeState" );
		return body && health_of( body ) > 0 && read< std::uint8_t >( body, o_life ) == 0;
	}

	void* scene_node( C_BaseEntity* body )
	{
		LUA_OFFSET( o_node, "C_BaseEntity", "m_pGameSceneNode" );
		return read< void* >( body, o_node );
	}

	bool dormant( C_BaseEntity* body )
	{
		LUA_OFFSET( o_dormant, "CGameSceneNode", "m_bDormant" );
		return read< bool >( scene_node( body ), o_dormant, true );
	}

	Vector3D origin_of( C_BaseEntity* body )
	{
		LUA_OFFSET( o_origin, "CGameSceneNode", "m_vecAbsOrigin" );
		return read< Vector3D >( scene_node( body ), o_origin );
	}

	int team_of( C_BaseEntity* entity )
	{
		LUA_OFFSET( o_team, "C_BaseEntity", "m_iTeamNum" );
		return read< std::uint8_t >( entity, o_team );
	}

	void push_entity( lua_State* L, C_BaseEntity* entity )
	{
		const int index = entity ? EntitySystem::GetEntityIndex( entity ) : -1;
		if ( index < 0 ) {
			lua_pushnil( L );
			return;
		}

		auto* ref    = static_cast< entity_ref_t* >( lua_newuserdatauv( L, sizeof( entity_ref_t ), 0 ) );
		ref->m_index = index;
		luaL_setmetatable( L, k_entity_meta );
	}

	int entity_index( lua_State* L, const int index )
	{
		return static_cast< const entity_ref_t* >( luaL_checkudata( L, index, k_entity_meta ) )->m_index;
	}

	C_BaseEntity* check_entity( lua_State* L, const int index = 1 )
	{
		const int entity_number = entity_index( L, index );
		C_BaseEntity* entity    = EntitySystem::GetEntityByIndex( entity_number );
		if ( !entity )
			luaL_error( L, "entity %d is gone", entity_number );
		return entity;
	}

	C_BaseEntity* opt_entity( lua_State* L, const int index )
	{
		if ( lua_isnoneornil( L, index ) )
			return nullptr;
		return EntitySystem::GetEntityByIndex( entity_index( L, index ) );
	}

	/* ---- callbacks ---- */

	int l_callbacks_register( lua_State* L )
	{
		const char* name = luaL_checkstring( L, 1 );
		luaL_checktype( L, 2, LUA_TFUNCTION );

		lua_getfield( L, LUA_REGISTRYINDEX, "botox.callbacks" );
		if ( lua_getfield( L, -1, name ) != LUA_TTABLE ) {
			lua_pop( L, 1 );
			lua_newtable( L );
			lua_pushvalue( L, -1 );
			lua_setfield( L, -3, name );
		}

		const lua_Integer size = static_cast< lua_Integer >( lua_rawlen( L, -1 ) );
		lua_pushvalue( L, 2 );
		lua_rawseti( L, -2, size + 1 );
		return 0;
	}

	int l_callbacks_unregister( lua_State* L )
	{
		const char* name = luaL_checkstring( L, 1 );
		luaL_checktype( L, 2, LUA_TFUNCTION );

		lua_getfield( L, LUA_REGISTRYINDEX, "botox.callbacks" );
		if ( lua_getfield( L, -1, name ) != LUA_TTABLE )
			return 0;

		const int list         = lua_gettop( L );
		const lua_Integer size = static_cast< lua_Integer >( lua_rawlen( L, list ) );

		for ( lua_Integer i = 1; i <= size; i++ ) {
			lua_rawgeti( L, list, i );
			const bool same = lua_rawequal( L, -1, 2 );
			lua_pop( L, 1 );
			if ( !same )
				continue;

			for ( lua_Integer j = i; j < size; j++ ) {
				lua_rawgeti( L, list, j + 1 );
				lua_rawseti( L, list, j );
			}
			lua_pushnil( L );
			lua_rawseti( L, list, size );
			break;
		}

		return 0;
	}

	/* ---- input ( game window only ) ---- */

	bool window_focused( )
	{
		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		return process == GetCurrentProcessId( );
	}

	bool menu_open( )
	{
		return LUA_MENU_OPEN;
	}

	bool keys_blocked( )
	{
		return menu_open( ) || !window_focused( );
	}

	bool key_down( const int key )
	{
		return key > 0 && key < 256 && window_focused( ) && ( GetAsyncKeyState( key ) & 0x8000 ) != 0;
	}

	/* botox check_input: 0 always ( off while the menu is open ), 1 hold, 2 toggle on release. keyed on the live element address */
	bool check_bind( const key_bind_t* bind )
	{
		const bool blocked = keys_blocked( );

		switch ( bind->m_key_style ) {
		case 0: return !menu_open( );
		case 1: return key_down( bind->m_key ) && !blocked;
		case 2: {
			/* ponytail: polled edge, a press + release between two get( ) calls is missed */
			static std::unordered_map< const key_bind_t*, std::pair< bool, bool > > s_state;
			auto& [ was_down, on ] = s_state[ bind ];
			const bool down        = key_down( bind->m_key );
			if ( was_down && !down && !blocked )
				on = !on;
			was_down = down;
			return on;
		}
		default: return false;
		}
	}

	/* ---- ui ---- */

	int create_element( lua_State* L, element_t&& element )
	{
		script_t* script = n_lua_api::script_of( L );
		int index        = 0;

		{
			std::lock_guard< std::mutex > lock( g_lua.m_mutex );
			g_lua.apply_saved( *script, element );
			script->m_elements.push_back( std::move( element ) );
			index = static_cast< int >( script->m_elements.size( ) ) - 1;
		}

		auto* ref    = static_cast< element_ref_t* >( lua_newuserdatauv( L, sizeof( element_ref_t ), 0 ) );
		ref->m_index = index;
		luaL_setmetatable( L, k_element_meta );
		return 1;
	}

	element_t make_element( lua_State* L, const n_lua::e_element_type type )
	{
		element_t element{ };
		element.m_type  = type;
		element.m_label = luaL_checkstring( L, 1 );
		return element;
	}

	int l_ui_checkbox( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_checkbox );
		element.m_bool    = lua_toboolean( L, 2 );
		return create_element( L, std::move( element ) );
	}

	int l_ui_slider_int( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_slider_int );
		element.m_int_min = static_cast< int >( luaL_checkinteger( L, 2 ) );
		element.m_int_max = static_cast< int >( luaL_checkinteger( L, 3 ) );
		element.m_int     = std::clamp( static_cast< int >( luaL_optinteger( L, 4, element.m_int_min ) ), element.m_int_min, element.m_int_max );
		element.m_format  = luaL_optstring( L, 5, "%d" );
		return create_element( L, std::move( element ) );
	}

	int l_ui_slider_float( lua_State* L )
	{
		element_t element   = make_element( L, n_lua::element_slider_float );
		element.m_float_min = check_float( L, 2 );
		element.m_float_max = check_float( L, 3 );
		element.m_float     = std::clamp( opt_float( L, 4, element.m_float_min ), element.m_float_min, element.m_float_max );
		element.m_format    = luaL_optstring( L, 5, "%.2f" );
		return create_element( L, std::move( element ) );
	}

	int l_ui_combo( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_combo );
		luaL_checktype( L, 2, LUA_TTABLE );

		const lua_Integer size = static_cast< lua_Integer >( lua_rawlen( L, 2 ) );
		for ( lua_Integer i = 1; i <= size; i++ ) {
			lua_rawgeti( L, 2, i );
			element.m_items.emplace_back( luaL_checkstring( L, -1 ) );
			lua_pop( L, 1 );
		}

		if ( element.m_items.empty( ) )
			return luaL_error( L, "ui.combo: items table is empty" );

		element.m_int = std::clamp( static_cast< int >( luaL_optinteger( L, 3, 1 ) ) - 1, 0, static_cast< int >( element.m_items.size( ) ) - 1 );
		return create_element( L, std::move( element ) );
	}

	int l_ui_color( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_color );
		for ( int i = 0; i < 4; i++ )
			element.m_color[ i ] = std::clamp( static_cast< float >( luaL_optinteger( L, 2 + i, 255 ) ) / 255.f, 0.f, 1.f );
		return create_element( L, std::move( element ) );
	}

	int l_ui_keybind( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_keybind );
		element.m_bind    = key_bind_t{ std::clamp( static_cast< int >( luaL_optinteger( L, 2, 0 ) ), 0, 255 ),
                                     std::clamp( static_cast< int >( luaL_optinteger( L, 3, 1 ) ), 0, 2 ) };
		return create_element( L, std::move( element ) );
	}

	int l_ui_button( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_button );
		if ( !lua_isnoneornil( L, 2 ) ) {
			luaL_checktype( L, 2, LUA_TFUNCTION );
			lua_pushvalue( L, 2 );
			element.m_callback = luaL_ref( L, LUA_REGISTRYINDEX );
		}
		return create_element( L, std::move( element ) );
	}

	int l_ui_text( lua_State* L )
	{
		return create_element( L, make_element( L, n_lua::element_text ) );
	}

	int l_ui_input( lua_State* L )
	{
		element_t element = make_element( L, n_lua::element_input );
		strncpy_s( element.m_text, luaL_optstring( L, 2, "" ), _TRUNCATE );
		return create_element( L, std::move( element ) );
	}

	int element_index( lua_State* L )
	{
		return static_cast< const element_ref_t* >( luaL_checkudata( L, 1, k_element_meta ) )->m_index;
	}

	/* never call lua under g_lua.m_mutex: any push / error can run a __gc finalizer that re-enters ui ( std::mutex is not recursive ) */
	bool copy_element( lua_State* L, const int index, element_t& out, bool* active = nullptr )
	{
		std::lock_guard< std::mutex > lock( g_lua.m_mutex );
		auto& elements = n_lua_api::script_of( L )->m_elements;
		if ( index < 0 || index >= static_cast< int >( elements.size( ) ) )
			return false;

		element_t& element = elements[ index ];
		if ( active && element.m_type == n_lua::element_keybind )
			*active = ( element.m_bind.m_key_style == 0 || element.m_bind.m_key ) && check_bind( &element.m_bind );

		out = element;
		return true;
	}

	int l_element_get( lua_State* L )
	{
		element_t element{ };
		bool active = false;
		if ( !copy_element( L, element_index( L ), element, &active ) )
			return luaL_error( L, "ui element is gone" );

		switch ( element.m_type ) {
		case n_lua::element_checkbox: lua_pushboolean( L, element.m_bool ); return 1;
		case n_lua::element_slider_int: lua_pushinteger( L, element.m_int ); return 1;
		case n_lua::element_slider_float: lua_pushnumber( L, element.m_float ); return 1;
		case n_lua::element_combo:
			lua_pushinteger( L, element.m_int + 1 );
			lua_pushstring( L, element.m_items[ element.m_int ].c_str( ) );
			return 2;
		case n_lua::element_color:
			for ( const float channel : element.m_color )
				lua_pushinteger( L, static_cast< lua_Integer >( channel * 255.f + 0.5f ) );
			return 4;
		case n_lua::element_keybind:
			lua_pushboolean( L, active );
			lua_pushinteger( L, element.m_bind.m_key );
			lua_pushinteger( L, element.m_bind.m_key_style );
			return 3;
		case n_lua::element_input: lua_pushstring( L, element.m_text ); return 1;
		case n_lua::element_text: lua_pushstring( L, element.m_label.c_str( ) ); return 1;
		default: lua_pushnil( L ); return 1;
		}
	}

	int l_element_set( lua_State* L )
	{
		const int index = element_index( L );
		element_t element{ };
		if ( !copy_element( L, index, element ) )
			return luaL_error( L, "ui element is gone" );

		switch ( element.m_type ) {
		case n_lua::element_checkbox: element.m_bool = lua_toboolean( L, 2 ); break;
		case n_lua::element_slider_int:
			element.m_int = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ), element.m_int_min, element.m_int_max );
			break;
		case n_lua::element_slider_float: element.m_float = std::clamp( check_float( L, 2 ), element.m_float_min, element.m_float_max ); break;
		case n_lua::element_combo:
			element.m_int = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ) - 1, 0, static_cast< int >( element.m_items.size( ) ) - 1 );
			break;
		case n_lua::element_color:
			for ( int i = 0; i < 4; i++ )
				element.m_color[ i ] = std::clamp( static_cast< float >( luaL_optinteger( L, 2 + i, 255 ) ) / 255.f, 0.f, 1.f );
			break;
		case n_lua::element_keybind:
			element.m_bind.m_key       = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ), 0, 255 );
			element.m_bind.m_key_style = std::clamp( static_cast< int >( luaL_optinteger( L, 3, element.m_bind.m_key_style ) ), 0, 2 );
			break;
		case n_lua::element_input: strncpy_s( element.m_text, luaL_checkstring( L, 2 ), _TRUNCATE ); break;
		case n_lua::element_text: element.m_label = luaL_checkstring( L, 2 ); break;
		default: break;
		}

		script_t* script = n_lua_api::script_of( L );
		std::lock_guard< std::mutex > lock( g_lua.m_mutex );
		if ( index >= static_cast< int >( script->m_elements.size( ) ) )
			return 0;

		element_t& live = script->m_elements[ index ];
		live.m_bool     = element.m_bool;
		live.m_int      = element.m_int;
		live.m_float    = element.m_float;
		live.m_bind     = element.m_bind;
		std::memcpy( live.m_color, element.m_color, sizeof( live.m_color ) );
		std::memcpy( live.m_text, element.m_text, sizeof( live.m_text ) );
		if ( live.m_type == n_lua::element_text )
			live.m_label = std::move( element.m_label );

		script->m_dirty = true;
		return 0;
	}

	int l_element_visible( lua_State* L )
	{
		const int index   = element_index( L );
		const bool change = lua_gettop( L ) >= 2;
		const bool value  = change && lua_toboolean( L, 2 );

		bool found = false, shown = false;
		{
			std::lock_guard< std::mutex > lock( g_lua.m_mutex );
			auto& elements = n_lua_api::script_of( L )->m_elements;
			if ( index >= 0 && index < static_cast< int >( elements.size( ) ) ) {
				if ( change )
					elements[ index ].m_visible = value;
				shown = elements[ index ].m_visible;
				found = true;
			}
		}

		if ( !found )
			return luaL_error( L, "ui element is gone" );

		lua_pushboolean( L, shown );
		return 1;
	}

	int l_element_label( lua_State* L )
	{
		element_t element{ };
		if ( !copy_element( L, element_index( L ), element ) )
			return luaL_error( L, "ui element is gone" );

		lua_pushstring( L, element.m_label.c_str( ) );
		return 1;
	}

	/* ---- render: paint callback only ( game thread queue, swapped to the render thread at the end of the paint ) ---- */

	enum e_draw : int { draw_line, draw_rect, draw_rect_filled, draw_gradient, draw_circle, draw_circle_filled, draw_poly, draw_text, draw_image };

	enum e_text_flag : int { text_flag_none = 0, text_flag_shadow = 1, text_flag_outline = 2 };

	struct draw_t {
		e_draw m_type          = draw_line;
		std::vector< ImVec2 > m_points;
		unsigned int m_color   = 0xFFFFFFFFu;
		unsigned int m_color2  = 0u;
		float m_thickness      = 1.f;
		float m_rounding       = 0.f;
		float m_radius         = 0.f;
		int m_segments         = 0;
		bool m_outline         = false;
		std::string m_text;
		int m_font             = 0;
		float m_size           = 0.f;
		int m_flags            = text_flag_shadow;
	};

	std::vector< draw_t > s_queue;
	std::vector< draw_t > s_ready;
	std::mutex s_ready_mutex;

	/* botox font ids -> the one atlas font at the id's pixel size ( 0 = font's own size ) */
	float font_size( const int id )
	{
		static constexpr float sizes[ ] = { 12.f, 12.f, 12.f, 12.f, 12.f, 29.f, 24.f };
		return id >= 0 && id < static_cast< int >( std::size( sizes ) ) ? sizes[ id ] : 0.f;
	}

	float base_size( const ImFont* font )
	{
#if IMGUI_VERSION_NUM >= 19200
		return font->LegacySize;
#else
		return font->FontSize;
#endif
	}

	ImFont* default_font( )
	{
		if ( !ImGui::GetCurrentContext( ) )
			return nullptr;
		ImGuiIO& io = ImGui::GetIO( );
		if ( io.FontDefault )
			return io.FontDefault;
		return io.Fonts && io.Fonts->Fonts.Size > 0 ? io.Fonts->Fonts[ 0 ] : nullptr;
	}

	void require_paint( lua_State* L )
	{
		if ( !n_lua_api::s_in_paint )
			luaL_error( L, "render functions only work inside the paint callback" );
	}

	draw_t& queue( const e_draw type )
	{
		draw_t& draw = s_queue.emplace_back( );
		draw.m_type  = type;
		return draw;
	}

	int l_color( lua_State* L )
	{
		const auto channel = [ L ]( const int index, const lua_Integer fallback ) {
			return static_cast< unsigned int >( std::clamp< lua_Integer >( luaL_optinteger( L, index, fallback ), 0, 255 ) );
		};

		lua_pushinteger( L, static_cast< lua_Integer >( IM_COL32( channel( 1, 255 ), channel( 2, 255 ), channel( 3, 255 ), channel( 4, 255 ) ) ) );
		return 1;
	}

	int l_render_screen_size( lua_State* L )
	{
		const bool ready = ImGui::GetCurrentContext( ) != nullptr;
		lua_pushnumber( L, ready ? ImGui::GetIO( ).DisplaySize.x : 0.f );
		lua_pushnumber( L, ready ? ImGui::GetIO( ).DisplaySize.y : 0.f );
		return 2;
	}

	int l_render_text( lua_State* L )
	{
		require_paint( L );

		draw_t& draw  = queue( draw_text );
		draw.m_points = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ) };
		draw.m_text   = luaL_checkstring( L, 3 );
		draw.m_color  = opt_color( L, 4 );
		draw.m_font   = static_cast< int >( luaL_optinteger( L, 5, 0 ) );
		draw.m_flags  = static_cast< int >( luaL_optinteger( L, 6, text_flag_shadow ) );
		draw.m_size   = opt_float( L, 7, 0.f );
		return 0;
	}

	/* game thread read of the atlas font ( botox did the same ). measured at the font's own size and scaled:
	   imgui 1.92 would bake a new size on demand, off the render thread */
	int l_render_text_size( lua_State* L )
	{
		require_paint( L );

		const char* text = luaL_checkstring( L, 1 );
		ImFont* font     = default_font( );
		if ( !font || base_size( font ) <= 0.f ) {
			lua_pushnumber( L, 0 );
			lua_pushnumber( L, 0 );
			return 2;
		}

		float size = opt_float( L, 3, 0.f );
		if ( size <= 0.f )
			size = font_size( static_cast< int >( luaL_optinteger( L, 2, 0 ) ) );
		const float scale = size > 0.f ? size / base_size( font ) : 1.f;

		const ImVec2 dims = font->CalcTextSizeA( base_size( font ), FLT_MAX, 0.f, text );
		lua_pushnumber( L, dims.x * scale );
		lua_pushnumber( L, dims.y * scale );
		return 2;
	}

	int l_render_line( lua_State* L )
	{
		require_paint( L );
		draw_t& draw      = queue( draw_line );
		draw.m_points     = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ), ImVec2( check_float( L, 3 ), check_float( L, 4 ) ) };
		draw.m_color      = opt_color( L, 5 );
		draw.m_thickness  = opt_float( L, 6, 1.f );
		return 0;
	}

	int push_rect( lua_State* L, const bool filled )
	{
		require_paint( L );
		draw_t& draw     = queue( filled ? draw_rect_filled : draw_rect );
		draw.m_points    = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ), ImVec2( check_float( L, 3 ), check_float( L, 4 ) ) };
		draw.m_color     = opt_color( L, 5 );
		draw.m_rounding  = opt_float( L, filled ? 6 : 7, 0.f );
		if ( !filled )
			draw.m_thickness = opt_float( L, 6, 1.f );
		return 0;
	}

	int l_render_rect( lua_State* L )
	{
		return push_rect( L, false );
	}

	int l_render_rect_filled( lua_State* L )
	{
		return push_rect( L, true );
	}

	int l_render_gradient( lua_State* L )
	{
		require_paint( L );
		draw_t& draw    = queue( draw_gradient );
		draw.m_points   = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ), ImVec2( check_float( L, 3 ), check_float( L, 4 ) ) };
		draw.m_color    = opt_color( L, 5 );
		draw.m_color2   = opt_color( L, 6 );
		draw.m_rounding = opt_float( L, 7, 0.f );
		return 0;
	}

	int l_render_circle( lua_State* L )
	{
		require_paint( L );
		draw_t& draw     = queue( draw_circle );
		draw.m_points    = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ) };
		draw.m_radius    = check_float( L, 3 );
		draw.m_color     = opt_color( L, 4 );
		draw.m_segments  = static_cast< int >( luaL_optinteger( L, 5, 32 ) );
		draw.m_thickness = opt_float( L, 6, 1.f );
		return 0;
	}

	int l_render_circle_filled( lua_State* L )
	{
		require_paint( L );
		draw_t& draw    = queue( draw_circle_filled );
		draw.m_points   = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ) };
		draw.m_radius   = check_float( L, 3 );
		draw.m_color    = opt_color( L, 4 );
		draw.m_segments = static_cast< int >( luaL_optinteger( L, 5, 32 ) );
		return 0;
	}

	void push_poly( std::vector< ImVec2 >&& points, const unsigned int fill, const unsigned int outline, const bool has_outline, const float thickness )
	{
		draw_t& draw     = queue( draw_poly );
		draw.m_points    = std::move( points );
		draw.m_color     = fill;
		draw.m_color2    = outline;
		draw.m_outline   = has_outline;
		draw.m_thickness = thickness;
	}

	int l_render_triangle( lua_State* L )
	{
		require_paint( L );

		std::vector< ImVec2 > points = { ImVec2( check_float( L, 1 ), check_float( L, 2 ) ), ImVec2( check_float( L, 3 ), check_float( L, 4 ) ),
			                             ImVec2( check_float( L, 5 ), check_float( L, 6 ) ) };
		const unsigned int color     = opt_color( L, 7 );
		const bool filled            = lua_isnoneornil( L, 8 ) ? true : lua_toboolean( L, 8 );

		push_poly( std::move( points ), filled ? color : 0u, color, !filled, opt_float( L, 9, 1.f ) );
		return 0;
	}

	int l_render_poly( lua_State* L )
	{
		require_paint( L );
		luaL_checktype( L, 1, LUA_TTABLE );

		const int count = std::min( static_cast< int >( lua_rawlen( L, 1 ) ) / 2, 32 );
		if ( count < 3 )
			return luaL_error( L, "render.poly needs at least 3 points ( x1, y1, x2, y2, x3, y3 )" );

		std::vector< ImVec2 > points( static_cast< std::size_t >( count ) );
		for ( int i = 0; i < count; i++ ) {
			lua_rawgeti( L, 1, i * 2 + 1 );
			lua_rawgeti( L, 1, i * 2 + 2 );
			points[ i ] = ImVec2( static_cast< float >( luaL_checknumber( L, -2 ) ), static_cast< float >( luaL_checknumber( L, -1 ) ) );
			lua_pop( L, 2 );
		}

		const bool has_outline = !lua_isnoneornil( L, 3 );
		push_poly( std::move( points ), opt_color( L, 2 ), has_outline ? opt_color( L, 3 ) : 0u, has_outline, opt_float( L, 4, 1.f ) );
		return 0;
	}

	int l_render_world_to_screen( lua_State* L )
	{
		require_paint( L );

		Vector2D screen{ };
		if ( !ImGui::GetCurrentContext( ) || !Math::WorldToScreen( check_vector( L, 1 ), screen ) ) {
			lua_pushnil( L );
			return 1;
		}

		lua_pushnumber( L, screen.x );
		lua_pushnumber( L, screen.y );
		return 2;
	}

	/* ---- images: load_image reads the header only ( lua_image.h ), the render thread creates the texture on the first draw.
	   uservalue 1 = "path|stamp": a new stamp = the file changed on disk ---- */

	constexpr int k_image_max_side = 8192;

	struct image_ref_t {
		int m_width;
		int m_height;
	};

	const image_ref_t* check_image( lua_State* L )
	{
		return static_cast< const image_ref_t* >( luaL_checkudata( L, 1, k_image_meta ) );
	}

	int l_render_load_image( lua_State* L )
	{
		const std::string name = luaL_checkstring( L, 1 );
		const bool absolute    = ( name.size( ) > 1 && name[ 1 ] == ':' ) || name.starts_with( "\\\\" );
		const std::string path = absolute ? name : g_lua.folder( ).string( ) + "\\images\\" + name;

		int width = 0, height = 0;
		std::uint64_t stamp = 0;
		const char* why     = n_lua_image::probe( path.c_str( ), width, height, stamp );
		std::string error   = why ? why : "";
		if ( error.empty( ) && ( width > k_image_max_side || height > k_image_max_side ) )
			error = std::format( "{}x{}, max {} px a side", width, height, k_image_max_side );

		if ( !error.empty( ) ) {
			lua_pushnil( L );
			lua_pushstring( L, std::format( "render.load_image: {}: {}", path, error ).c_str( ) );
			return 2;
		}

		auto* image     = static_cast< image_ref_t* >( lua_newuserdatauv( L, sizeof( image_ref_t ), 1 ) );
		image->m_width  = width;
		image->m_height = height;
		lua_pushstring( L, std::format( "{}|{:x}", path, stamp ).c_str( ) );
		lua_setiuservalue( L, -2, 1 );
		luaL_setmetatable( L, k_image_meta );
		return 1;
	}

	int l_render_image( lua_State* L )
	{
		require_paint( L );

		const image_ref_t* image = check_image( L );
		const float x = check_float( L, 2 ), y = check_float( L, 3 );
		float w = opt_float( L, 4, 0.f ), h = opt_float( L, 5, 0.f );
		if ( w <= 0.f && h <= 0.f ) {
			w = static_cast< float >( image->m_width );
			h = static_cast< float >( image->m_height );
		} else if ( h <= 0.f )
			h = w * static_cast< float >( image->m_height ) / static_cast< float >( image->m_width );
		else if ( w <= 0.f )
			w = h * static_cast< float >( image->m_width ) / static_cast< float >( image->m_height );

		lua_getiuservalue( L, 1, 1 );
		const char* key = lua_tostring( L, -1 );
		std::string text = key ? key : "";
		lua_pop( L, 1 );

		draw_t& draw    = queue( draw_image );
		draw.m_points   = { ImVec2( x, y ), ImVec2( x + w, y + h ) };
		draw.m_color    = opt_color( L, 6 );
		draw.m_rounding = opt_float( L, 7, 0.f );
		draw.m_text     = std::move( text );
		return 0;
	}

	int l_image_size( lua_State* L )
	{
		const image_ref_t* image = check_image( L );
		lua_pushinteger( L, image->m_width );
		lua_pushinteger( L, image->m_height );
		return 2;
	}

	template< class T >
	void com_release( T*& p )
	{
		if ( p )
			p->Release( );
		p = nullptr;
	}

	ID3D11ShaderResourceView* load_texture_wic( ID3D11Device* device, const std::string& path )
	{
		const HRESULT init = CoInitializeEx( nullptr, COINIT_MULTITHREADED );

		IWICImagingFactory* factory    = nullptr;
		IWICBitmapDecoder* decoder     = nullptr;
		IWICBitmapFrameDecode* frame   = nullptr;
		IWICFormatConverter* converter = nullptr;
		ID3D11Texture2D* texture       = nullptr;
		ID3D11ShaderResourceView* view = nullptr;
		UINT width = 0, height = 0;

		std::wstring wide( MultiByteToWideChar( CP_UTF8, 0, path.c_str( ), -1, nullptr, 0 ), L'\0' );
		if ( !wide.empty( ) )
			MultiByteToWideChar( CP_UTF8, 0, path.c_str( ), -1, wide.data( ), static_cast< int >( wide.size( ) ) );
		if ( SUCCEEDED( CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) ) ) &&
		     SUCCEEDED( factory->CreateDecoderFromFilename( wide.c_str( ), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder ) ) &&
		     SUCCEEDED( decoder->GetFrame( 0, &frame ) ) && SUCCEEDED( factory->CreateFormatConverter( &converter ) ) &&
		     SUCCEEDED( converter->Initialize( frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) ) &&
		     SUCCEEDED( converter->GetSize( &width, &height ) ) && width && height && width <= 16384 && height <= 16384 ) {
			std::vector< std::uint8_t > pixels( static_cast< std::size_t >( width ) * height * 4 );
			if ( SUCCEEDED( converter->CopyPixels( nullptr, width * 4, static_cast< UINT >( pixels.size( ) ), pixels.data( ) ) ) ) {
				D3D11_TEXTURE2D_DESC desc{ };
				desc.Width            = width;
				desc.Height           = height;
				desc.MipLevels        = 1;
				desc.ArraySize        = 1;
				desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
				desc.SampleDesc.Count = 1;
				desc.Usage            = D3D11_USAGE_IMMUTABLE;
				desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
				const D3D11_SUBRESOURCE_DATA data{ pixels.data( ), width * 4, 0 };
				if ( SUCCEEDED( device->CreateTexture2D( &desc, &data, &texture ) ) && FAILED( device->CreateShaderResourceView( texture, nullptr, &view ) ) )
					view = nullptr;
			}
		}

		com_release( texture );
		com_release( converter );
		com_release( frame );
		com_release( decoder );
		com_release( factory );
		if ( SUCCEEDED( init ) )
			CoUninitialize( );
		return view;
	}

	/* render thread only. hazard: ImGui_ImplDX11_Data ( imgui_impl_dx11.cpp ) starts with the device pointer */
	ID3D11ShaderResourceView* image_texture( const std::string& key )
	{
		static std::unordered_map< std::string, ID3D11ShaderResourceView* > s_textures;
		if ( const auto it = s_textures.find( key ); it != s_textures.end( ) )
			return it->second;

		ID3D11ShaderResourceView* view = nullptr;
		void* backend                  = ImGui::GetIO( ).BackendRendererUserData;
		ID3D11Device* device           = backend ? *static_cast< ID3D11Device** >( backend ) : nullptr;
		const std::string path         = key.substr( 0, key.rfind( '|' ) );
		if ( device )
			view = load_texture_wic( device, path );

		/* ponytail: textures live until the process ends ( eject leaks them ), drop on unload if scripts churn images */
		s_textures.emplace( key, view );
		return view;
	}

	void draw_one( ImDrawList* list, const draw_t& draw )
	{
		const auto& p = draw.m_points;

		switch ( draw.m_type ) {
		case draw_line: list->AddLine( p[ 0 ], p[ 1 ], draw.m_color, draw.m_thickness ); break;
		case draw_rect: list->AddRect( p[ 0 ], p[ 1 ], draw.m_color, draw.m_rounding, 0, draw.m_thickness ); break;
		case draw_rect_filled: list->AddRectFilled( p[ 0 ], p[ 1 ], draw.m_color, draw.m_rounding ); break;
		case draw_gradient: list->AddRectFilledMultiColor( p[ 0 ], p[ 1 ], draw.m_color, draw.m_color, draw.m_color2, draw.m_color2 ); break;
		case draw_circle: list->AddCircle( p[ 0 ], draw.m_radius, draw.m_color, draw.m_segments, draw.m_thickness ); break;
		case draw_circle_filled: list->AddCircleFilled( p[ 0 ], draw.m_radius, draw.m_color, draw.m_segments ); break;
		case draw_poly:
			if ( draw.m_color & IM_COL32_A_MASK )
				list->AddConvexPolyFilled( p.data( ), static_cast< int >( p.size( ) ), draw.m_color );
			if ( draw.m_outline )
				list->AddPolyline( p.data( ), static_cast< int >( p.size( ) ), draw.m_color2, ImDrawFlags_Closed, draw.m_thickness );
			break;
		case draw_text: {
			ImFont* font = default_font( );
			if ( !font )
				break;
			float size = draw.m_size > 0.f ? draw.m_size : font_size( draw.m_font );
			if ( size <= 0.f )
				size = base_size( font );

			const unsigned int shade = IM_COL32( 0, 0, 0, ( draw.m_color >> IM_COL32_A_SHIFT ) & 0xFF );
			const char* text         = draw.m_text.c_str( );
			if ( draw.m_flags & text_flag_outline ) {
				for ( int x = -1; x <= 1; x++ )
					for ( int y = -1; y <= 1; y++ )
						if ( x || y )
							list->AddText( font, size, ImVec2( p[ 0 ].x + x, p[ 0 ].y + y ), shade, text );
			} else if ( draw.m_flags & text_flag_shadow )
				list->AddText( font, size, ImVec2( p[ 0 ].x + 1.f, p[ 0 ].y + 1.f ), shade, text );
			list->AddText( font, size, p[ 0 ], draw.m_color, text );
			break;
		}
		case draw_image:
			if ( ID3D11ShaderResourceView* view = image_texture( draw.m_text ) )
				list->AddImageRounded( static_cast< void* >( view ), p[ 0 ], p[ 1 ], ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), draw.m_color, draw.m_rounding );
			break;
		}
	}

	/* ---- entity methods ---- */

	int l_entities_local( lua_State* L )
	{
		push_entity( L, local_player( ) );
		return 1;
	}

	int l_entities_get( lua_State* L )
	{
		push_entity( L, EntitySystem::GetEntityByIndex( static_cast< int >( luaL_checkinteger( L, 1 ) ) ) );
		return 1;
	}

	int l_entities_from_handle( lua_State* L )
	{
		push_entity( L, from_handle( static_cast< std::uint32_t >( luaL_checkinteger( L, 1 ) ) ) );
		return 1;
	}

	int l_entities_highest_index( lua_State* L )
	{
		lua_pushinteger( L, EntitySystem::GetHighestEntityIndex( ) );
		return 1;
	}

	/* pawns of the player controllers ( slots 1..64 ) */
	int l_entities_players( lua_State* L )
	{
		const bool include_dead    = lua_toboolean( L, 1 );
		const bool include_dormant = lua_toboolean( L, 2 );

		lua_newtable( L );
		lua_Integer count = 0;

		if ( !in_game( ) )
			return 1;

		for ( int i = 1; i <= k_max_clients; i++ ) {
			C_BaseEntity* controller = EntitySystem::GetEntityByIndex( i );
			if ( !is_controller( controller ) )
				continue;

			C_BaseEntity* pawn = pawn_of( controller );
			if ( !pawn )
				continue;
			if ( !include_dead && !alive( pawn ) )
				continue;
			if ( !include_dormant && dormant( pawn ) )
				continue;

			push_entity( L, pawn );
			lua_rawseti( L, -2, ++count );
		}

		return 1;
	}

	int l_entities_by_class( lua_State* L )
	{
		const char* wanted = luaL_checkstring( L, 1 );

		lua_newtable( L );
		lua_Integer count = 0;

		const int highest = EntitySystem::GetHighestEntityIndex( );
		for ( int i = 0; i <= highest; i++ ) {
			C_BaseEntity* entity = EntitySystem::GetEntityByIndex( i );
			if ( !entity || std::strcmp( class_of( entity ), wanted ) != 0 )
				continue;

			push_entity( L, entity );
			lua_rawseti( L, -2, ++count );
		}

		return 1;
	}

	int l_entity_index( lua_State* L )
	{
		lua_pushinteger( L, entity_index( L, 1 ) );
		return 1;
	}

	int l_entity_ptr( lua_State* L )
	{
		push_address( L, check_entity( L ) );
		return 1;
	}

	int l_entity_is_valid( lua_State* L )
	{
		lua_pushboolean( L, EntitySystem::GetEntityByIndex( entity_index( L, 1 ) ) != nullptr );
		return 1;
	}

	int l_entity_is_player( lua_State* L )
	{
		C_BaseEntity* entity = check_entity( L );
		lua_pushboolean( L, is_pawn( entity ) || is_controller( entity ) );
		return 1;
	}

	int l_entity_is_alive( lua_State* L )
	{
		lua_pushboolean( L, alive( pawn_of( check_entity( L ) ) ) );
		return 1;
	}

	int l_entity_is_dormant( lua_State* L )
	{
		lua_pushboolean( L, dormant( pawn_of( check_entity( L ) ) ) );
		return 1;
	}

	int l_entity_is_enemy( lua_State* L )
	{
		C_BaseEntity* entity = pawn_of( check_entity( L ) );
		C_BaseEntity* local  = local_player( );
		lua_pushboolean( L, local && entity && local != entity && team_of( local ) != team_of( entity ) );
		return 1;
	}

	int l_entity_team( lua_State* L )
	{
		lua_pushinteger( L, team_of( check_entity( L ) ) );
		return 1;
	}

	int l_entity_health( lua_State* L )
	{
		lua_pushinteger( L, health_of( pawn_of( check_entity( L ) ) ) );
		return 1;
	}

	int l_entity_armor( lua_State* L )
	{
		LUA_OFFSET( o_armor, "C_CSPlayerPawn", "m_ArmorValue" );
		C_BaseEntity* body = pawn_of( check_entity( L ) );
		lua_pushinteger( L, is_pawn( body ) ? read< std::int32_t >( body, o_armor ) : 0 );
		return 1;
	}

	int l_entity_flags( lua_State* L )
	{
		LUA_OFFSET( o_flags, "C_BaseEntity", "m_fFlags" );
		lua_pushinteger( L, read< std::uint32_t >( pawn_of( check_entity( L ) ), o_flags ) );
		return 1;
	}

	int l_entity_move_type( lua_State* L )
	{
		LUA_OFFSET( o_move_type, "C_BaseEntity", "m_MoveType" );
		lua_pushinteger( L, read< std::uint8_t >( pawn_of( check_entity( L ) ), o_move_type ) );
		return 1;
	}

	int l_entity_origin( lua_State* L )
	{
		C_BaseEntity* body = pawn_of( check_entity( L ) );
		if ( !body )
			return 0;
		push_vector( L, origin_of( body ) );
		return 3;
	}

	int l_entity_velocity( lua_State* L )
	{
		LUA_OFFSET( o_velocity, "C_BaseEntity", "m_vecAbsVelocity" );
		C_BaseEntity* body = pawn_of( check_entity( L ) );
		if ( !body )
			return 0;
		push_vector( L, read< Vector3D >( body, o_velocity ) );
		return 3;
	}

	/* view offset = the same read C_BaseEntity::GetEyePosition does, without its null scene node deref */
	int l_entity_eye_position( lua_State* L )
	{
		LUA_OFFSET( o_view_offset, "C_BaseModelEntity", "m_vecViewOffset" );
		C_BaseEntity* body = pawn_of( check_entity( L ) );
		if ( !body )
			return 0;
		Vector3D eye = origin_of( body );
		if ( is_pawn( body ) )
			eye = eye + read< Vector3D >( body, o_view_offset );
		push_vector( L, eye );
		return 3;
	}

	int l_entity_mins_maxs( lua_State* L )
	{
		LUA_OFFSET( o_collision, "C_BaseEntity", "m_pCollision" );
		LUA_OFFSET( o_mins, "CCollisionProperty", "m_vecMins" );
		LUA_OFFSET( o_maxs, "CCollisionProperty", "m_vecMaxs" );

		void* collision = read< void* >( pawn_of( check_entity( L ) ), o_collision );
		if ( !collision )
			return 0;

		push_vector( L, read< Vector3D >( collision, o_mins ) );
		push_vector( L, read< Vector3D >( collision, o_maxs ) );
		return 6;
	}

	int l_entity_class_name( lua_State* L )
	{
		lua_pushstring( L, class_of( check_entity( L ) ) );
		return 1;
	}

	int l_entity_name( lua_State* L )
	{
		LUA_OFFSET( o_name, "CBasePlayerController", "m_iszPlayerName" );
		C_BaseEntity* entity     = check_entity( L );
		C_BaseEntity* controller = controller_of( entity );

		char name[ 128 ] = { };
		if ( controller && o_name && seh_copy( name, reinterpret_cast< const char* >( controller ) + o_name, sizeof( name ) - 1 ) && name[ 0 ] )
			lua_pushstring( L, name );
		else
			lua_pushstring( L, class_of( entity ) );
		return 1;
	}

	int l_entity_weapon( lua_State* L )
	{
		LUA_OFFSET( o_services, "C_BasePlayerPawn", "m_pWeaponServices" );
		LUA_OFFSET( o_active, "CPlayer_WeaponServices", "m_hActiveWeapon" );

		C_BaseEntity* body = pawn_of( check_entity( L ) );
		void* services     = is_pawn( body ) ? read< void* >( body, o_services ) : nullptr;
		push_entity( L, services ? from_handle( read< std::uint32_t >( services, o_active, 0xFFFFFFFFu ) ) : nullptr );
		return 1;
	}

	/* econ entities only ( weapons, knives, grenades, wearables ): the item def index sits past the end of anything else */
	bool is_econ( C_BaseEntity* entity )
	{
		static constexpr const char* parts[ ] = { "Weapon", "Knife", "C4", "Grenade", "Flashbang", "Molotov", "Incendiary", "Decoy", "Taser", "Econ" };
		const char* name                      = class_of( entity );
		return std::any_of( std::begin( parts ), std::end( parts ), [ name ]( const char* part ) { return std::strstr( name, part ) != nullptr; } );
	}

	int l_entity_weapon_id( lua_State* L )
	{
		LUA_OFFSET( o_manager, "C_EconEntity", "m_AttributeManager" );
		LUA_OFFSET( o_item, "C_AttributeContainer", "m_Item" );
		LUA_OFFSET( o_definition, "C_EconItemView", "m_iItemDefinitionIndex" );

		C_BaseEntity* entity = check_entity( L );
		const bool known     = is_econ( entity ) && o_manager && o_item && o_definition;
		lua_pushinteger( L, known ? read< std::uint16_t >( entity, o_manager + o_item + o_definition ) : -1 );
		return 1;
	}

	/* players only: scene node = CSkeletonInstance, CModelState + 0x80 = bone array ( entities.h CModelState ) */
	int l_entity_bone_position( lua_State* L )
	{
		LUA_OFFSET( o_model_state, "CSkeletonInstance", "m_modelState" );

		C_BaseEntity* body = pawn_of( check_entity( L ) );
		const int bone     = static_cast< int >( luaL_checkinteger( L, 2 ) );
		if ( bone < 0 || bone >= 256 )
			return luaL_error( L, "bone %d out of range", bone );
		if ( !is_pawn( body ) || !o_model_state )
			return 0;

		void* node             = scene_node( body );
		const CBoneData* bones = node ? read< const CBoneData* >( node, o_model_state + 0x80 ) : nullptr;
		if ( !bones )
			return 0;

		CBoneData data{ };
		if ( !seh_copy( &data, bones + bone, sizeof( data ) ) )
			return 0;

		push_vector( L, data.position );
		return 3;
	}

	/* type names shared by get_prop / set_prop */
	enum e_value_type { value_int, value_float, value_bool, value_short, value_byte, value_vector, value_string, value_handle };

	e_value_type check_value_type( lua_State* L, const int index )
	{
		static const char* const names[ ] = { "int", "float", "bool", "short", "byte", "vector", "string", "handle", nullptr };
		return static_cast< e_value_type >( luaL_checkoption( L, index, "int", names ) );
	}

	int push_value( lua_State* L, const word_t address, const e_value_type type )
	{
		const void* source = reinterpret_cast< const void* >( address );

		switch ( type ) {
		case value_float: {
			float value = 0.f;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			lua_pushnumber( L, value );
			return 1;
		}
		case value_bool: {
			unsigned char value = 0;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			lua_pushboolean( L, value != 0 );
			return 1;
		}
		case value_short: {
			short value = 0;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			lua_pushinteger( L, value );
			return 1;
		}
		case value_byte: {
			unsigned char value = 0;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			lua_pushinteger( L, value );
			return 1;
		}
		case value_vector: {
			Vector3D value{ };
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			push_vector( L, value );
			return 3;
		}
		case value_string: {
			const int length = seh_strlen( static_cast< const char* >( source ), 4096 );
			if ( length < 0 )
				return luaL_error( L, "bad read" );
			lua_pushlstring( L, static_cast< const char* >( source ), static_cast< std::size_t >( length ) );
			return 1;
		}
		case value_handle: {
			std::uint32_t value = 0;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			push_entity( L, from_handle( value ) );
			return 1;
		}
		default: {
			int value = 0;
			if ( !seh_copy( &value, source, sizeof( value ) ) )
				return luaL_error( L, "bad read" );
			lua_pushinteger( L, value );
			return 1;
		}
		}
	}

	void write_value( lua_State* L, const word_t address, const e_value_type type, const int value_index )
	{
		void* const target = reinterpret_cast< void* >( address );
		bool ok            = false;

		switch ( type ) {
		case value_float: {
			const float value = check_float( L, value_index );
			ok                = seh_write( target, &value, sizeof( value ) );
			break;
		}
		case value_bool: {
			const unsigned char value = lua_toboolean( L, value_index ) ? 1 : 0;
			ok                        = seh_write( target, &value, sizeof( value ) );
			break;
		}
		case value_short: {
			const short value = static_cast< short >( luaL_checkinteger( L, value_index ) );
			ok                = seh_write( target, &value, sizeof( value ) );
			break;
		}
		case value_byte: {
			const unsigned char value = static_cast< unsigned char >( luaL_checkinteger( L, value_index ) );
			ok                        = seh_write( target, &value, sizeof( value ) );
			break;
		}
		case value_vector: {
			const Vector3D value = check_vector( L, value_index );
			ok                   = seh_write( target, &value, sizeof( value ) );
			break;
		}
		case value_string: luaL_error( L, "string props are read only" ); return;
		default: {
			const int value = static_cast< int >( luaL_checkinteger( L, value_index ) );
			ok              = seh_write( target, &value, sizeof( value ) );
			break;
		}
		}

		if ( !ok )
			luaL_error( L, "bad write" );
	}

	std::uint32_t check_netvar( lua_State* L, const int index )
	{
		const char* name            = luaL_checkstring( L, index );
		const std::uint32_t offset  = netvar_offset( name );
		if ( !offset )
			luaL_error( L, "no schema field '%s' ( format: \"C_BaseEntity->m_iHealth\", the declaring class )", name );
		return offset;
	}

	/* entity:get_prop( "C_BaseEntity->m_iHealth", "int", extra_offset ) */
	int l_entity_get_prop( lua_State* L )
	{
		C_BaseEntity* entity = check_entity( L );
		const word_t address = reinterpret_cast< word_t >( entity ) + check_netvar( L, 2 ) + static_cast< word_t >( luaL_optinteger( L, 4, 0 ) );
		return push_value( L, address, check_value_type( L, 3 ) );
	}

	int l_entity_set_prop( lua_State* L )
	{
		C_BaseEntity* entity = check_entity( L );
		const word_t address = reinterpret_cast< word_t >( entity ) + check_netvar( L, 2 );
		write_value( L, address, check_value_type( L, 3 ), 4 );
		return 0;
	}

	int l_entity_eq( lua_State* L )
	{
		lua_pushboolean( L, entity_index( L, 1 ) == entity_index( L, 2 ) );
		return 1;
	}

	int l_entity_tostring( lua_State* L )
	{
		lua_pushfstring( L, "entity(%d)", entity_index( L, 1 ) );
		return 1;
	}

	/* ---- engine ---- */

	int l_engine_in_game( lua_State* L )
	{
		lua_pushboolean( L, in_game( ) );
		return 1;
	}

	int l_engine_connected( lua_State* L )
	{
		lua_pushboolean( L, Interfaces::pEngineClient && Interfaces::pEngineClient->IsConnected( ) );
		return 1;
	}

	/* controller index ( player slot + 1 ), entities.get( it ) works with every getter through pawn_of */
	int l_engine_local_index( lua_State* L )
	{
		CCSPlayerController* controller = local_controller( );
		lua_pushinteger( L, controller ? EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( controller ) ) : 0 );
		return 1;
	}

	int l_engine_max_clients( lua_State* L )
	{
		lua_pushinteger( L, k_max_clients );
		return 1;
	}

	int l_engine_view_angles( lua_State* L )
	{
		const Vector3D* angles = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
		push_vector( L, angles ? *angles : Vector3D( ) );
		return 3;
	}

	int l_engine_player_info( lua_State* L )
	{
		LUA_OFFSET( o_name, "CBasePlayerController", "m_iszPlayerName" );
		LUA_OFFSET( o_steam, "CBasePlayerController", "m_steamID" );

		const int index          = static_cast< int >( luaL_checkinteger( L, 1 ) );
		C_BaseEntity* controller = EntitySystem::GetEntityByIndex( index );
		if ( !is_controller( controller ) ) {
			lua_pushnil( L );
			return 1;
		}

		char name[ 128 ] = { };
		if ( o_name )
			seh_copy( name, reinterpret_cast< const char* >( controller ) + o_name, sizeof( name ) - 1 );
		const std::uint64_t steam = read< std::uint64_t >( controller, o_steam );

		lua_newtable( L );
		set_field( L, "name", name );
		set_field( L, "user_id", static_cast< lua_Integer >( index - 1 ) );
		set_field( L, "steam_id", std::to_string( steam ).c_str( ) );
		set_field( L, "xuid", static_cast< lua_Integer >( steam ) );
		set_field( L, "friends_id", static_cast< lua_Integer >( steam & 0xFFFFFFFFull ) );
		set_bool( L, "bot", steam == 0 );
		set_bool( L, "hltv", false );
		return 1;
	}

	/* cs2 user id = player slot */
	int l_engine_player_for_user_id( lua_State* L )
	{
		const lua_Integer slot = luaL_checkinteger( L, 1 );
		const int index        = slot >= 0 && slot < k_max_clients ? static_cast< int >( slot ) + 1 : 0;
		lua_pushinteger( L, index && is_controller( EntitySystem::GetEntityByIndex( index ) ) ? index : 0 );
		return 1;
	}

	/* m_iPing = round trip ms, split even out / in */
	int l_engine_latency( lua_State* L )
	{
		LUA_OFFSET( o_ping, "CCSPlayerController", "m_iPing" );
		const float half = static_cast< float >( read< std::uint32_t >( local_controller( ), o_ping ) ) / 2000.f;
		lua_pushnumber( L, half );
		lua_pushnumber( L, half );
		return 2;
	}

	/* ---- globals: no CGlobalVars in the sdk, rebuilt from the clock / tick base ---- */

	double s_frametime = 0.0;
	lua_Integer s_framecount = 0;

	double clock_seconds( )
	{
		static LARGE_INTEGER s_frequency{ }, s_start{ };
		if ( !s_frequency.QuadPart ) {
			QueryPerformanceFrequency( &s_frequency );
			QueryPerformanceCounter( &s_start );
		}
		LARGE_INTEGER now{ };
		QueryPerformanceCounter( &now );
		return static_cast< double >( now.QuadPart - s_start.QuadPart ) / static_cast< double >( s_frequency.QuadPart );
	}

	std::uint32_t tick_base( )
	{
		LUA_OFFSET( o_tick_base, "CBasePlayerController", "m_nTickBase" );
		return read< std::uint32_t >( local_controller( ), o_tick_base );
	}

	int l_globals_realtime( lua_State* L )
	{
		lua_pushnumber( L, clock_seconds( ) );
		return 1;
	}

	int l_globals_curtime( lua_State* L )
	{
		lua_pushnumber( L, TICKS_TO_TIME( static_cast< float >( tick_base( ) ) ) );
		return 1;
	}

	int l_globals_frametime( lua_State* L )
	{
		lua_pushnumber( L, s_frametime );
		return 1;
	}

	int l_globals_tickcount( lua_State* L )
	{
		lua_pushinteger( L, tick_base( ) );
		return 1;
	}

	int l_globals_tickinterval( lua_State* L )
	{
		lua_pushnumber( L, TICK_INTERVAL );
		return 1;
	}

	int l_globals_framecount( lua_State* L )
	{
		lua_pushinteger( L, s_framecount );
		return 1;
	}

	int l_globals_maxclients( lua_State* L )
	{
		lua_pushinteger( L, k_max_clients );
		return 1;
	}

	/* ---- cvar: value union by hl2sdk EConVarType ---- */

	enum e_cvar_type : std::uint32_t { cvar_bool, cvar_int16, cvar_uint16, cvar_int32, cvar_uint32, cvar_int64, cvar_uint64, cvar_float32, cvar_float64, cvar_string };

	CConVar* find_cvar( lua_State* L )
	{
		return Interfaces::pConVar ? Interfaces::pConVar->GetConVar( luaL_checkstring( L, 1 ) ) : nullptr;
	}

	bool cvar_number( CConVar* var, double& out )
	{
		const CVarValue& v = var->value;
		switch ( var->nType ) {
		case cvar_bool: out = v.i1; return true;
		case cvar_int16: out = v.i16; return true;
		case cvar_uint16: out = v.u16; return true;
		case cvar_int32: out = v.i32; return true;
		case cvar_uint32: out = v.u32; return true;
		case cvar_int64: out = static_cast< double >( v.i64 ); return true;
		case cvar_uint64: out = static_cast< double >( v.u64 ); return true;
		case cvar_float32: out = v.fl; return true;
		case cvar_float64: out = v.db; return true;
		case cvar_string: out = v.sz ? std::atof( v.sz ) : 0.0; return true;
		default: return false;
		}
	}

	int l_cvar_exists( lua_State* L )
	{
		lua_pushboolean( L, find_cvar( L ) != nullptr );
		return 1;
	}

	int l_cvar_get_int( lua_State* L )
	{
		CConVar* var = find_cvar( L );
		double value = 0.0;
		if ( !var || !cvar_number( var, value ) )
			lua_pushnil( L );
		else if ( var->nType == cvar_int64 || var->nType == cvar_uint64 )
			lua_pushinteger( L, static_cast< lua_Integer >( var->value.i64 ) );
		else
			lua_pushinteger( L, static_cast< lua_Integer >( value ) );
		return 1;
	}

	int l_cvar_get_float( lua_State* L )
	{
		CConVar* var = find_cvar( L );
		double value = 0.0;
		if ( !var || !cvar_number( var, value ) )
			lua_pushnil( L );
		else
			lua_pushnumber( L, value );
		return 1;
	}

	int l_cvar_get_string( lua_State* L )
	{
		CConVar* var = find_cvar( L );
		double value = 0.0;
		if ( !var )
			lua_pushnil( L );
		else if ( var->nType == cvar_string )
			lua_pushstring( L, var->value.sz ? var->value.sz : "" );
		else if ( var->nType == cvar_float32 || var->nType == cvar_float64 )
			lua_pushstring( L, std::format( "{}", var->nType == cvar_float32 ? var->value.fl : var->value.db ).c_str( ) );
		else if ( cvar_number( var, value ) )
			lua_pushstring( L, std::to_string( static_cast< long long >( value ) ).c_str( ) );
		else
			lua_pushnil( L );
		return 1;
	}

	/* raw value write ( no change callbacks ). string cvars own their buffer: read only here */
	int l_cvar_set( lua_State* L )
	{
		CConVar* var = find_cvar( L );
		if ( !var )
			return luaL_error( L, "no cvar '%s'", lua_tostring( L, 1 ) );

		const double value = lua_isboolean( L, 2 ) ? ( lua_toboolean( L, 2 ) ? 1.0 : 0.0 ) : luaL_checknumber( L, 2 );
		CVarValue& v       = var->value;
		switch ( var->nType ) {
		case cvar_bool: v.i1 = value != 0.0; break;
		case cvar_int16: v.i16 = static_cast< short >( value ); break;
		case cvar_uint16: v.u16 = static_cast< std::uint16_t >( value ); break;
		case cvar_int32: v.i32 = static_cast< int >( value ); break;
		case cvar_uint32: v.u32 = static_cast< std::uint32_t >( value ); break;
		case cvar_int64: v.i64 = lua_isinteger( L, 2 ) ? lua_tointeger( L, 2 ) : static_cast< std::int64_t >( value ); break;
		case cvar_uint64: v.u64 = static_cast< std::uint64_t >( lua_isinteger( L, 2 ) ? lua_tointeger( L, 2 ) : static_cast< std::int64_t >( value ) ); break;
		case cvar_float32: v.fl = static_cast< float >( value ); break;
		case cvar_float64: v.db = value; break;
		default: warn_once( "cvar.set on string / vector cvars" ); break;
		}
		return 0;
	}

	/* ---- config: every botox variable by its variables.h name ( core/config port ) ---- */

#ifdef LUA_HAS_CONFIG
	variable_object_t& check_variable( lua_State* L )
	{
		const char* name = luaL_checkstring( L, 1 );
		for ( variable_object_t& variable : g_config.m_variables )
			if ( variable.m_name && std::strcmp( variable.m_name, name ) == 0 )
				return variable;
		luaL_error( L, "config: no variable '%s'", name );
		return g_config.m_variables.front( );
	}

	template< class T >
	bool holds( const variable_object_t& variable )
	{
		return variable.m_value.type( ) == typeid( T );
	}

	const char* type_name( const variable_object_t& variable )
	{
		if ( holds< bool >( variable ) ) return "bool";
		if ( holds< int >( variable ) ) return "int";
		if ( holds< float >( variable ) ) return "float";
		if ( holds< std::string >( variable ) ) return "string";
		if ( holds< c_color >( variable ) ) return "color";
		if ( holds< key_bind_t >( variable ) ) return "keybind";
		if ( holds< font_setting_t >( variable ) ) return "font";
		if ( holds< std::vector< bool > >( variable ) ) return "bool[]";
		if ( holds< std::vector< int > >( variable ) ) return "int[]";
		if ( holds< std::vector< float > >( variable ) ) return "float[]";
		if ( holds< std::vector< std::string > >( variable ) ) return "string[]";
		if ( holds< std::vector< c_color > >( variable ) ) return "color[]";
		return "unknown";
	}

	std::uint8_t color_channel( lua_State* L, const int index )
	{
		return static_cast< std::uint8_t >( std::clamp< lua_Integer >( luaL_optinteger( L, index, 255 ), 0, 255 ) );
	}

	template< class T, class push_t >
	int push_vector_table( lua_State* L, const std::vector< T >& values, push_t&& push )
	{
		lua_createtable( L, static_cast< int >( values.size( ) ), 0 );
		for ( std::size_t i = 0; i < values.size( ); i++ ) {
			push( values[ i ] );
			lua_rawseti( L, -2, static_cast< lua_Integer >( i + 1 ) );
		}
		return 1;
	}

	template< class T, class read_t >
	void set_vector_table( lua_State* L, std::vector< T >& values, read_t&& read_value )
	{
		luaL_checktype( L, 2, LUA_TTABLE );
		for ( std::size_t i = 0; i < values.size( ); i++ ) {
			if ( lua_rawgeti( L, 2, static_cast< lua_Integer >( i + 1 ) ) != LUA_TNIL )
				values[ i ] = read_value( );
			lua_pop( L, 1 );
		}
	}

	int l_config_get( lua_State* L )
	{
		variable_object_t& variable = check_variable( L );

		if ( holds< bool >( variable ) ) lua_pushboolean( L, variable.get< bool >( ) );
		else if ( holds< int >( variable ) ) lua_pushinteger( L, variable.get< int >( ) );
		else if ( holds< float >( variable ) ) lua_pushnumber( L, variable.get< float >( ) );
		else if ( holds< std::string >( variable ) ) lua_pushstring( L, variable.get< std::string >( ).c_str( ) );
		else if ( holds< c_color >( variable ) ) {
			for ( const std::uint8_t channel : variable.get< c_color >( ).get_colors( ) )
				lua_pushinteger( L, channel );
			return 4;
		} else if ( holds< font_setting_t >( variable ) ) {
			const font_setting_t& font = variable.get< font_setting_t >( );
			lua_pushstring( L, font.m_name.c_str( ) );
			lua_pushinteger( L, font.m_size );
			return 2;
		} else if ( holds< key_bind_t >( variable ) ) {
			const key_bind_t& bind = variable.get< key_bind_t >( );
			lua_pushinteger( L, bind.m_key );
			lua_pushinteger( L, bind.m_key_style );
			return 2;
		} else if ( holds< std::vector< bool > >( variable ) ) {
			const auto& values = variable.get< std::vector< bool > >( );
			lua_createtable( L, static_cast< int >( values.size( ) ), 0 );
			for ( std::size_t i = 0; i < values.size( ); i++ ) {
				lua_pushboolean( L, values[ i ] );
				lua_rawseti( L, -2, static_cast< lua_Integer >( i + 1 ) );
			}
		} else if ( holds< std::vector< int > >( variable ) )
			return push_vector_table( L, variable.get< std::vector< int > >( ), [ L ]( const int value ) { lua_pushinteger( L, value ); } );
		else if ( holds< std::vector< float > >( variable ) )
			return push_vector_table( L, variable.get< std::vector< float > >( ), [ L ]( const float value ) { lua_pushnumber( L, value ); } );
		else if ( holds< std::vector< std::string > >( variable ) )
			return push_vector_table( L, variable.get< std::vector< std::string > >( ),
			                          [ L ]( const std::string& value ) { lua_pushstring( L, value.c_str( ) ); } );
		else if ( holds< std::vector< c_color > >( variable ) ) {
			/* each colour = { r, g, b, a } */
			auto& values = variable.get< std::vector< c_color > >( );
			lua_createtable( L, static_cast< int >( values.size( ) ), 0 );
			for ( std::size_t i = 0; i < values.size( ); i++ ) {
				lua_createtable( L, 4, 0 );
				for ( int c = 0; c < 4; c++ ) {
					lua_pushinteger( L, values[ i ].get_colors( )[ c ] );
					lua_rawseti( L, -2, c + 1 );
				}
				lua_rawseti( L, -2, static_cast< lua_Integer >( i + 1 ) );
			}
		} else
			lua_pushnil( L );
		return 1;
	}

	int l_config_set( lua_State* L )
	{
		variable_object_t& variable = check_variable( L );

		if ( holds< bool >( variable ) ) variable.get< bool >( ) = lua_toboolean( L, 2 );
		else if ( holds< int >( variable ) ) variable.get< int >( ) = static_cast< int >( luaL_checkinteger( L, 2 ) );
		else if ( holds< float >( variable ) ) variable.get< float >( ) = check_float( L, 2 );
		else if ( holds< std::string >( variable ) ) variable.get< std::string >( ) = luaL_checkstring( L, 2 );
		else if ( holds< c_color >( variable ) )
			variable.get< c_color >( ) = c_color( color_channel( L, 2 ), color_channel( L, 3 ), color_channel( L, 4 ), color_channel( L, 5 ) );
		else if ( holds< font_setting_t >( variable ) ) {
			/* ponytail: botox also flagged a font reload here, the cs2 renderer port has to pick the change up itself */
			font_setting_t& font = variable.get< font_setting_t >( );
			font.m_name          = luaL_checkstring( L, 2 );
			font.m_size          = static_cast< int >( luaL_optinteger( L, 3, font.m_size ) );
		} else if ( holds< key_bind_t >( variable ) ) {
			key_bind_t& bind = variable.get< key_bind_t >( );
			bind.m_key       = std::clamp( static_cast< int >( luaL_checkinteger( L, 2 ) ), 0, 255 );
			bind.m_key_style = std::clamp( static_cast< int >( luaL_optinteger( L, 3, bind.m_key_style ) ), 0, 2 );
		} else if ( holds< std::vector< bool > >( variable ) ) {
			auto& values = variable.get< std::vector< bool > >( );
			luaL_checktype( L, 2, LUA_TTABLE );
			for ( std::size_t i = 0; i < values.size( ); i++ ) {
				if ( lua_rawgeti( L, 2, static_cast< lua_Integer >( i + 1 ) ) != LUA_TNIL )
					values[ i ] = lua_toboolean( L, -1 );
				lua_pop( L, 1 );
			}
		} else if ( holds< std::vector< int > >( variable ) )
			set_vector_table( L, variable.get< std::vector< int > >( ), [ L ]( ) { return static_cast< int >( luaL_checkinteger( L, -1 ) ); } );
		else if ( holds< std::vector< float > >( variable ) )
			set_vector_table( L, variable.get< std::vector< float > >( ), [ L ]( ) { return check_float( L, -1 ); } );
		else if ( holds< std::vector< std::string > >( variable ) )
			set_vector_table( L, variable.get< std::vector< std::string > >( ), [ L ]( ) { return std::string( luaL_checkstring( L, -1 ) ); } );
		else if ( holds< std::vector< c_color > >( variable ) )
			set_vector_table( L, variable.get< std::vector< c_color > >( ), [ L ]( ) {
				luaL_checktype( L, -1, LUA_TTABLE );
				std::uint8_t channels[ 4 ] = { 255, 255, 255, 255 };
				for ( int i = 0; i < 4; i++ ) {
					if ( lua_rawgeti( L, -1, i + 1 ) == LUA_TNUMBER )
						channels[ i ] = static_cast< std::uint8_t >( std::clamp< lua_Integer >( lua_tointeger( L, -1 ), 0, 255 ) );
					lua_pop( L, 1 );
				}
				return c_color( channels[ 0 ], channels[ 1 ], channels[ 2 ], channels[ 3 ] );
			} );
		else
			return luaL_error( L, "config: cannot set this type" );
		return 0;
	}

	int l_config_type( lua_State* L )
	{
		lua_pushstring( L, type_name( check_variable( L ) ) );
		return 1;
	}

	int l_config_reset( lua_State* L )
	{
		variable_object_t& variable = check_variable( L );
		variable.m_value            = variable.m_default;
		return 0;
	}

	int l_config_list( lua_State* L )
	{
		lua_createtable( L, 0, static_cast< int >( g_config.m_variables.size( ) ) );
		for ( const variable_object_t& variable : g_config.m_variables ) {
			if ( !variable.m_name )
				continue;
			lua_pushstring( L, type_name( variable ) );
			lua_setfield( L, -2, variable.m_name );
		}
		return 1;
	}
#endif

	/* ---- trace ---- */

	struct trace_job_t {
		Vector3D m_start, m_end;
		CRay* m_ray;
		CTraceFilter* m_filter;
		CGameTrace* m_trace;
		bool m_ok;
	};

	int run_trace( lua_State* L, const Vector3D& start, const Vector3D& end, const Vector3D* mins, const Vector3D* maxs, const int mask_index,
	               const int skip_index )
	{
		const std::uint64_t mask = static_cast< std::uint64_t >( luaL_optinteger( L, mask_index, static_cast< lua_Integer >( MASK_SHOT ) ) );
		C_BaseEntity* skip       = lua_isnoneornil( L, skip_index ) ? local_player( ) : opt_entity( L, skip_index );

		CRay ray{ };
		/* hazard: hull layout unverified. hl2sdk Ray_t = union { Hull_t { mins, maxs } } + type 2, the sdk CRay names Mins / Maxs:
		   both get the box, line traces stay the zeroed ray TraceManager::TraceLine uses */
		if ( mins && maxs ) {
			ray.Start = *mins;
			ray.End   = *maxs;
			ray.Mins  = *mins;
			ray.Maxs  = *maxs;
			ray.Type  = 2;
		}

		CTraceFilter filter{ reinterpret_cast< C_CSPlayerPawn* >( skip ), mask, 3, 15 };
		CGameTrace trace{ };

		trace_job_t job{ start, end, &ray, &filter, &trace, false };
		const bool ran = seh_run(
			[]( void* context ) {
				auto* job = static_cast< trace_job_t* >( context );
				job->m_ok = TraceManager::TraceShape( job->m_start, job->m_end, job->m_ray, job->m_filter, job->m_trace );
			},
			&job );
		if ( !ran )
			return luaL_error( L, "trace: crashed inside the engine" );

		lua_newtable( L );
		set_field( L, "fraction", static_cast< lua_Number >( trace.Fraction ) );
		set_field( L, "x", static_cast< lua_Number >( trace.Position.x ) );
		set_field( L, "y", static_cast< lua_Number >( trace.Position.y ) );
		set_field( L, "z", static_cast< lua_Number >( trace.Position.z ) );
		set_field( L, "normal_x", static_cast< lua_Number >( trace.Normal.x ) );
		set_field( L, "normal_y", static_cast< lua_Number >( trace.Normal.y ) );
		set_field( L, "normal_z", static_cast< lua_Number >( trace.Normal.z ) );
		set_field( L, "contents", static_cast< lua_Integer >( trace.Contents ) );
		set_field( L, "hitgroup", static_cast< lua_Integer >( trace.Hitbox ? read< int >( trace.Hitbox, offsetof( CHitbox, GroupID ) ) : 0 ) );
		set_field( L, "hitbox", static_cast< lua_Integer >( trace.Hitbox ? read< std::uint16_t >( trace.Hitbox, offsetof( CHitbox, HitboxIndex ) ) : 0 ) );
		set_field( L, "surface", "" );
		set_bool( L, "hit", trace.DidHit( ) );
		set_bool( L, "start_solid", trace.AllSolid );
		set_bool( L, "all_solid", trace.AllSolid );

		push_entity( L, trace.Entity );
		lua_setfield( L, -2, "entity" );
		return 1;
	}

	int l_trace_line( lua_State* L )
	{
		return run_trace( L, check_vector( L, 1 ), check_vector( L, 4 ), nullptr, nullptr, 7, 8 );
	}

	int l_trace_hull( lua_State* L )
	{
		const Vector3D mins = check_vector( L, 7 ), maxs = check_vector( L, 10 );
		return run_trace( L, check_vector( L, 1 ), check_vector( L, 4 ), &mins, &maxs, 13, 14 );
	}

	/* ---- input ---- */

	int l_input_is_key_down( lua_State* L )
	{
		lua_pushboolean( L, key_down( static_cast< int >( luaL_checkinteger( L, 1 ) ) ) );
		return 1;
	}

	int l_input_mouse_pos( lua_State* L )
	{
		POINT point{ };
		GetCursorPos( &point );
		if ( window_focused( ) ) {
			ScreenToClient( GetForegroundWindow( ), &point );
			const ImVec2 scale = botox_client_scale( );
			point.x            = static_cast< LONG >( point.x * scale.x );
			point.y            = static_cast< LONG >( point.y * scale.y );
		}
		lua_pushinteger( L, point.x );
		lua_pushinteger( L, point.y );
		return 2;
	}

	int l_input_menu_open( lua_State* L )
	{
		lua_pushboolean( L, menu_open( ) );
		return 1;
	}

	int l_input_keys_blocked( lua_State* L )
	{
		lua_pushboolean( L, keys_blocked( ) );
		return 1;
	}

	/* ---- mem: raw access, every read/write seh guarded ---- */

	int l_mem_module( lua_State* L )
	{
		push_address( L, GetModuleHandleA( luaL_checkstring( L, 1 ) ) );
		return 1;
	}

	int l_mem_find_pattern( lua_State* L )
	{
		const char* module_name = luaL_checkstring( L, 1 );
		const char* pattern     = luaL_checkstring( L, 2 );
		push_address( L, GetModuleHandleA( module_name ) ? Utils::Memory::SignatureScan( module_name, pattern ) : nullptr );
		return 1;
	}

	int l_mem_interface( lua_State* L )
	{
		using create_fn = void* ( * )( const char*, int* );

		HMODULE base  = GetModuleHandleA( luaL_checkstring( L, 1 ) );
		auto create   = base ? reinterpret_cast< create_fn >( GetProcAddress( base, "CreateInterface" ) ) : nullptr;
		push_address( L, create ? create( luaL_checkstring( L, 2 ), nullptr ) : nullptr );
		return 1;
	}

	int l_mem_export( lua_State* L )
	{
		HMODULE base = GetModuleHandleA( luaL_checkstring( L, 1 ) );
		push_address( L, base ? reinterpret_cast< void* >( GetProcAddress( base, luaL_checkstring( L, 2 ) ) ) : nullptr );
		return 1;
	}

	template< class T >
	int l_mem_read( lua_State* L )
	{
		const word_t address = check_address( L, 1 );

		T value{ };
		if ( !seh_copy( &value, reinterpret_cast< const void* >( address ), sizeof( T ) ) )
			return luaL_error( L, "mem: bad read at %p", reinterpret_cast< void* >( address ) );

		if constexpr ( std::is_floating_point_v< T > )
			lua_pushnumber( L, value );
		else
			lua_pushinteger( L, static_cast< lua_Integer >( value ) );
		return 1;
	}

	template< class T >
	int l_mem_write( lua_State* L )
	{
		const word_t address = check_address( L, 1 );

		T value{ };
		if constexpr ( std::is_floating_point_v< T > )
			value = static_cast< T >( luaL_checknumber( L, 2 ) );
		else
			value = static_cast< T >( luaL_checkinteger( L, 2 ) );

		if ( !seh_write( reinterpret_cast< void* >( address ), &value, sizeof( T ) ) )
			return luaL_error( L, "mem: bad write at %p", reinterpret_cast< void* >( address ) );
		return 0;
	}

	int l_mem_read_string( lua_State* L )
	{
		const word_t address = check_address( L, 1 );
		const int max        = static_cast< int >( std::clamp< lua_Integer >( luaL_optinteger( L, 2, 256 ), 0, 1 << 20 ) );
		const int length     = seh_strlen( reinterpret_cast< const char* >( address ), max );
		if ( length < 0 )
			return luaL_error( L, "mem: bad read at %p", reinterpret_cast< void* >( address ) );

		lua_pushlstring( L, reinterpret_cast< const char* >( address ), static_cast< std::size_t >( length ) );
		return 1;
	}

	int l_mem_write_string( lua_State* L )
	{
		const word_t address = check_address( L, 1 );
		std::size_t length   = 0;
		const char* text     = luaL_checklstring( L, 2, &length );

		if ( !seh_write( reinterpret_cast< void* >( address ), text, length + 1 ) )
			return luaL_error( L, "mem: bad write at %p", reinterpret_cast< void* >( address ) );
		return 0;
	}

	int l_mem_read_bytes( lua_State* L )
	{
		const word_t address   = check_address( L, 1 );
		const std::size_t size = static_cast< std::size_t >( std::clamp< lua_Integer >( luaL_checkinteger( L, 2 ), 0, 1 << 20 ) );

		std::string out( size, '\0' );
		if ( size && !seh_copy( out.data( ), reinterpret_cast< const void* >( address ), size ) )
			return luaL_error( L, "mem: bad read at %p", reinterpret_cast< void* >( address ) );

		lua_pushlstring( L, out.data( ), out.size( ) );
		return 1;
	}

	int l_mem_write_bytes( lua_State* L )
	{
		const word_t address = check_address( L, 1 );
		std::size_t length   = 0;
		const char* bytes    = luaL_checklstring( L, 2, &length );

		if ( length && !seh_write( reinterpret_cast< void* >( address ), bytes, length ) )
			return luaL_error( L, "mem: bad write at %p", reinterpret_cast< void* >( address ) );
		return 0;
	}

	int l_mem_vfunc( lua_State* L )
	{
		const word_t object     = check_address( L, 1 );
		const lua_Integer index = luaL_checkinteger( L, 2 );

		word_t table = 0, function = 0;
		if ( !seh_copy( &table, reinterpret_cast< const void* >( object ), sizeof( table ) ) ||
		     !seh_copy( &function, reinterpret_cast< const void* >( table + static_cast< word_t >( index ) * sizeof( word_t ) ), sizeof( function ) ) )
			return luaL_error( L, "mem: bad vtable at %p", reinterpret_cast< void* >( object ) );

		lua_pushinteger( L, static_cast< lua_Integer >( function ) );
		return 1;
	}

	/* mem.call( address, "thiscall", this, args... ): integer args in order, rax back. the convention is only checked */
	int l_mem_call( lua_State* L )
	{
		static const char* const conventions[ ] = { "cdecl", "stdcall", "thiscall", "fastcall", nullptr };

		const word_t function = check_address( L, 1 );
		const int convention  = luaL_checkoption( L, 2, "cdecl", conventions );
		const int args        = lua_gettop( L ) - 2;
		const int fixed       = convention == 2 ? 1 : convention == 3 ? 2 : 0;

		if ( args < fixed )
			return luaL_error( L, "mem.call: %s needs %d leading register arg(s)", conventions[ convention ], fixed );
		if ( args > static_cast< int >( k_max_call_args ) )
			return luaL_error( L, "mem.call: at most %d args", static_cast< int >( k_max_call_args ) );

		word_t values[ k_max_call_args ] = { };
		for ( int i = 0; i < args; i++ ) {
			const int index = i + 3;
			if ( lua_isboolean( L, index ) )
				values[ i ] = lua_toboolean( L, index ) ? 1 : 0;
			else if ( lua_isnil( L, index ) )
				values[ i ] = 0;
			else if ( lua_type( L, index ) == LUA_TSTRING )
				values[ i ] = reinterpret_cast< word_t >( lua_tostring( L, index ) );
			else
				values[ i ] = static_cast< word_t >( luaL_checkinteger( L, index ) );
		}

		if ( !function )
			return luaL_error( L, "mem.call: null function" );

		word_t result = 0;
		if ( !seh_invoke( k_invokers[ args ], function, values, &result ) )
			return luaL_error( L, "mem.call: crashed inside %p", reinterpret_cast< void* >( function ) );

		lua_pushinteger( L, static_cast< lua_Integer >( result ) );
		return 1;
	}

	int l_mem_alloc( lua_State* L )
	{
		const std::size_t size = static_cast< std::size_t >( std::clamp< lua_Integer >( luaL_checkinteger( L, 1 ), 1, 64 << 20 ) );
		void* memory           = std::calloc( 1, size );
		if ( !memory )
			return luaL_error( L, "mem.alloc: out of memory" );

		n_lua_api::script_of( L )->m_allocations.push_back( memory );
		push_address( L, memory );
		return 1;
	}

	int l_mem_free( lua_State* L )
	{
		void* memory      = reinterpret_cast< void* >( check_address( L, 1 ) );
		auto& allocations = n_lua_api::script_of( L )->m_allocations;

		const auto it = std::find( allocations.begin( ), allocations.end( ), memory );
		if ( it == allocations.end( ) )
			return luaL_error( L, "mem.free: not a mem.alloc block" );

		std::free( memory );
		allocations.erase( it );
		return 0;
	}

	int l_mem_protect( lua_State* L )
	{
		DWORD old_protect = 0;
		if ( !VirtualProtect( reinterpret_cast< void* >( check_address( L, 1 ) ), static_cast< SIZE_T >( luaL_checkinteger( L, 2 ) ),
		                      static_cast< DWORD >( luaL_checkinteger( L, 3 ) ), &old_protect ) ) {
			lua_pushnil( L );
			return 1;
		}

		lua_pushinteger( L, old_protect );
		return 1;
	}

	int l_mem_netvar( lua_State* L )
	{
		lua_pushinteger( L, netvar_offset( luaL_checkstring( L, 1 ) ) );
		return 1;
	}

	int l_mem_f2i( lua_State* L )
	{
		const float value  = check_float( L, 1 );
		std::uint32_t bits = 0;
		std::memcpy( &bits, &value, sizeof( bits ) );
		lua_pushinteger( L, bits );
		return 1;
	}

	int l_mem_i2f( lua_State* L )
	{
		const std::uint32_t bits = static_cast< std::uint32_t >( luaL_checkinteger( L, 1 ) );
		float value              = 0.f;
		std::memcpy( &value, &bits, sizeof( value ) );
		lua_pushnumber( L, value );
		return 1;
	}

	int l_mem_interfaces( lua_State* L )
	{
		const std::pair< const char*, const void* > list[ ] = {
			{ "schema_system", Interfaces::pSchemaSystem }, { "engine_client", Interfaces::pEngineClient },
			{ "input_system", Interfaces::pInputSystem },   { "convar", Interfaces::pConVar },
			{ "csgo_input", Interfaces::pCSGOInput },       { "entity_system", EntitySystem::pEntitySystem },
		};

		lua_createtable( L, 0, static_cast< int >( std::size( list ) ) );
		for ( const auto& [ name, pointer ] : list ) {
			push_address( L, pointer );
			lua_setfield( L, -2, name );
		}
		return 1;
	}

	/* ---- client ---- */

	int l_client_log( lua_State* L )
	{
		n_lua_api::console_msg( "[" + n_lua_api::script_of( L )->m_name + "] " + luaL_checkstring( L, 1 ) );
		return 0;
	}

	int l_client_name( lua_State* L )
	{
		lua_pushstring( L, n_lua_api::script_of( L )->m_name.c_str( ) );
		return 1;
	}

	int l_client_folder( lua_State* L )
	{
		lua_pushstring( L, g_lua.folder( ).string( ).c_str( ) );
		return 1;
	}

	int l_client_unload( lua_State* L )
	{
		g_lua.request( n_lua::request_unload, n_lua_api::script_of( L )->m_name );
		return 0;
	}

	int l_print( lua_State* L )
	{
		std::string line;
		const int count = lua_gettop( L );
		for ( int i = 1; i <= count; i++ ) {
			std::size_t length = 0;
			const char* text   = luaL_tolstring( L, i, &length );
			if ( i > 1 )
				line += '\t';
			line.append( text, length );
			lua_pop( L, 1 );
		}

		n_lua_api::console_msg( "[" + n_lua_api::script_of( L )->m_name + "] " + line );
		return 0;
	}

	/* ---- cmd: cs2 CUserCmd. moves scale -1..1 <-> botox -450..450, sidemove + = right ( cs2 leftmove + = left ) ---- */

	CUserCmd* check_cmd( lua_State* L )
	{
		luaL_checkudata( L, 1, k_cmd_meta );
		if ( !n_lua_api::s_cmd )
			luaL_error( L, "cmd is only valid inside its create_move / pre_prediction callback" );
		return reinterpret_cast< CUserCmd* >( n_lua_api::s_cmd );
	}

	int l_cmd_index( lua_State* L )
	{
		CUserCmd* cmd              = check_cmd( L );
		CBaseUserCmdPB* base       = cmd->CSGOUserCmd.BaseUserCmd;
		const std::string_view key = luaL_checkstring( L, 2 );
		const Vector3D angles      = base && base->ViewAngles ? base->ViewAngles->Angle : Vector3D( );

		if ( key == "command_number" ) lua_pushinteger( L, cmd->CommandNumber );
		else if ( key == "tick_count" ) lua_pushinteger( L, base ? base->ClientTick : 0 );
		else if ( key == "pitch" ) lua_pushnumber( L, angles.x );
		else if ( key == "yaw" ) lua_pushnumber( L, angles.y );
		else if ( key == "roll" ) lua_pushnumber( L, angles.z );
		else if ( key == "forwardmove" ) lua_pushnumber( L, base ? base->ForwardMove * k_move_scale : 0.f );
		else if ( key == "sidemove" ) lua_pushnumber( L, base ? -base->SideMove * k_move_scale : 0.f );
		else if ( key == "upmove" ) lua_pushnumber( L, base ? base->UpMove * k_move_scale : 0.f );
		else if ( key == "buttons" ) lua_pushinteger( L, static_cast< lua_Integer >( cmd->ButtonState.Value ) );
		else if ( key == "impulse" ) lua_pushinteger( L, base ? base->Impulse : 0 );
		else if ( key == "weaponselect" ) lua_pushinteger( L, base ? base->WeaponSelect : 0 );
		else if ( key == "weaponsubtype" ) lua_pushinteger( L, 0 );
		else if ( key == "random_seed" ) lua_pushinteger( L, base ? base->RandomSeed : 0 );
		else if ( key == "mousedx" ) lua_pushinteger( L, base ? base->MouseDX : 0 );
		else if ( key == "mousedy" ) lua_pushinteger( L, base ? base->MouseDY : 0 );
		else if ( key == "has_been_predicted" ) lua_pushboolean( L, false );
		else if ( key == "send_packet" ) lua_pushboolean( L, n_lua_api::s_send_packet ? *n_lua_api::s_send_packet : true );
		else if ( key == "ptr" ) push_address( L, cmd );
		else lua_pushnil( L );
		return 1;
	}

	float to_move( lua_State* L, const float sign )
	{
		return std::clamp( sign * check_float( L, 3 ) / k_move_scale, -1.f, 1.f );
	}

	int l_cmd_newindex( lua_State* L )
	{
		CUserCmd* cmd              = check_cmd( L );
		CBaseUserCmdPB* base       = cmd->CSGOUserCmd.BaseUserCmd;
		const std::string_view key = luaL_checkstring( L, 2 );

		if ( key == "buttons" ) {
			cmd->ButtonState.Value = static_cast< std::uint64_t >( luaL_checkinteger( L, 3 ) );
			return 0;
		}
		if ( key == "send_packet" ) {
			if ( n_lua_api::s_send_packet )
				*n_lua_api::s_send_packet = lua_toboolean( L, 3 );
			return 0;
		}
		/* out of scope ( view angle writes ) / the cmd array key */
		if ( key == "pitch" || key == "yaw" || key == "roll" || key == "command_number" || key == "weaponsubtype" ) {
			warn_once( "cmd." + std::string( key ) + " write" );
			return 0;
		}
		if ( !base )
			return luaL_error( L, "cmd has no base command" );

		if ( key == "forwardmove" ) base->ForwardMove = to_move( L, 1.f ), base->SetBits( BASE_BITS_FORWARDMOVE );
		else if ( key == "sidemove" ) base->SideMove = to_move( L, -1.f ), base->SetBits( BASE_BITS_LEFTMOVE );
		else if ( key == "upmove" ) base->UpMove = to_move( L, 1.f ), base->SetBits( BASE_BITS_UPMOVE );
		else if ( key == "tick_count" ) base->ClientTick = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_CLIENT_TICK );
		else if ( key == "impulse" ) base->Impulse = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_IMPULSE );
		else if ( key == "weaponselect" ) base->WeaponSelect = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_WEAPONSELECT );
		else if ( key == "random_seed" ) base->RandomSeed = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_RANDOMSEED );
		else if ( key == "mousedx" ) base->MouseDX = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_MOUSEDX );
		else if ( key == "mousedy" ) base->MouseDY = static_cast< int >( luaL_checkinteger( L, 3 ) ), base->SetBits( BASE_BITS_MOUSEDY );
		else
			return luaL_error( L, "cmd has no writable field '%s'", std::string( key ).c_str( ) );
		return 0;
	}

	/* ---- event: cs2 IGameEvent. hazard: vtable order from hl2sdk-cs2 igameevents.h ( unverified vs the live build ), every call
	   seh guarded so a wrong slot reads back the default instead of crashing ---- */

	enum e_event_slot : int {
		event_get_name    = 1,
		event_get_bool    = 6,
		event_get_int     = 7,
		event_get_uint64  = 8,
		event_get_float   = 9,
		event_get_string  = 10,
		event_get_pawn    = 18,
	};

	/* getters copy key+4 too: m_pad must be 0 */
	struct key_symbol_t {
		std::uint32_t m_hash;
		std::uint32_t m_pad;
		const char* m_name;
	};

	/* tier1 MurmurHash2LowerCase, GameEventKeySymbol_t seed */
	std::uint32_t murmur2_lower( const char* text, const std::uint32_t seed )
	{
		std::string lower = text;
		for ( char& c : lower )
			c = static_cast< char >( std::tolower( static_cast< unsigned char >( c ) ) );

		constexpr std::uint32_t m = 0x5bd1e995;
		std::uint32_t length      = static_cast< std::uint32_t >( lower.size( ) );
		std::uint32_t h           = seed ^ length;
		const auto* data          = reinterpret_cast< const unsigned char* >( lower.data( ) );

		while ( length >= 4 ) {
			std::uint32_t k = 0;
			std::memcpy( &k, data, 4 );
			k *= m;
			k ^= k >> 24;
			k *= m;
			h *= m;
			h ^= k;
			data += 4;
			length -= 4;
		}

		switch ( length ) {
		case 3: h ^= static_cast< std::uint32_t >( data[ 2 ] ) << 16; [[fallthrough]];
		case 2: h ^= static_cast< std::uint32_t >( data[ 1 ] ) << 8; [[fallthrough]];
		case 1:
			h ^= data[ 0 ];
			h *= m;
		}

		h ^= h >> 13;
		h *= m;
		h ^= h >> 15;
		return h;
	}

	struct event_job_t {
		void* m_event;
		int m_slot;
		key_symbol_t m_key;
		std::uint64_t m_default;
		double m_default_float;
		const char* m_default_string;
		std::uint64_t m_out;
		double m_out_float;
		const void* m_out_pointer;
	};

	template< class fn_t >
	fn_t event_fn( const event_job_t* job )
	{
		return reinterpret_cast< fn_t >( ( *static_cast< void*** >( job->m_event ) )[ job->m_slot ] );
	}

	event_job_t event_job( lua_State* L, const int slot, const char* key )
	{
		luaL_checkudata( L, 1, k_event_meta );
		if ( !n_lua_api::s_event )
			luaL_error( L, "event is only valid inside its callback" );

		event_job_t job{ };
		job.m_event = n_lua_api::s_event;
		job.m_slot  = slot;
		job.m_key   = { murmur2_lower( key, 0x31415926 ), 0u, key };
		return job;
	}

	int l_event_name( lua_State* L )
	{
		luaL_checkudata( L, 1, k_event_meta );
		if ( !n_lua_api::s_event )
			return luaL_error( L, "event is only valid inside its callback" );
		lua_pushstring( L, n_lua_api::event_name( n_lua_api::s_event ) );
		return 1;
	}

	int l_event_get_int( lua_State* L )
	{
		event_job_t job = event_job( L, event_get_int, luaL_checkstring( L, 2 ) );
		job.m_default   = job.m_out = static_cast< std::uint64_t >( luaL_optinteger( L, 3, 0 ) );
		seh_run(
			[]( void* context ) {
				auto* job  = static_cast< event_job_t* >( context );
				job->m_out = static_cast< std::uint64_t >( static_cast< std::int64_t >( event_fn< int ( * )( void*, const key_symbol_t*, int ) >( job )(
					job->m_event, &job->m_key, static_cast< int >( job->m_default ) ) ) );
			},
			&job );
		lua_pushinteger( L, static_cast< lua_Integer >( static_cast< std::int64_t >( job.m_out ) ) );
		return 1;
	}

	int l_event_get_float( lua_State* L )
	{
		event_job_t job     = event_job( L, event_get_float, luaL_checkstring( L, 2 ) );
		job.m_default_float = job.m_out_float = opt_float( L, 3, 0.f );
		seh_run(
			[]( void* context ) {
				auto* job        = static_cast< event_job_t* >( context );
				job->m_out_float = event_fn< float ( * )( void*, const key_symbol_t*, float ) >( job )( job->m_event, &job->m_key,
				                                                                                          static_cast< float >( job->m_default_float ) );
			},
			&job );
		lua_pushnumber( L, job.m_out_float );
		return 1;
	}

	int l_event_get_bool( lua_State* L )
	{
		event_job_t job = event_job( L, event_get_bool, luaL_checkstring( L, 2 ) );
		job.m_default   = job.m_out = lua_toboolean( L, 3 ) ? 1 : 0;
		seh_run(
			[]( void* context ) {
				auto* job  = static_cast< event_job_t* >( context );
				job->m_out = event_fn< bool ( * )( void*, const key_symbol_t*, bool ) >( job )( job->m_event, &job->m_key, job->m_default != 0 ) ? 1 : 0;
			},
			&job );
		lua_pushboolean( L, job.m_out != 0 );
		return 1;
	}

	int l_event_get_string( lua_State* L )
	{
		event_job_t job      = event_job( L, event_get_string, luaL_checkstring( L, 2 ) );
		job.m_default_string = luaL_optstring( L, 3, "" );
		job.m_out_pointer    = job.m_default_string;
		seh_run(
			[]( void* context ) {
				auto* job          = static_cast< event_job_t* >( context );
				job->m_out_pointer = event_fn< const char* ( * )( void*, const key_symbol_t*, const char* ) >( job )( job->m_event, &job->m_key,
				                                                                                                    job->m_default_string );
			},
			&job );
		const char* value = static_cast< const char* >( job.m_out_pointer );
		const int length  = value ? seh_strlen( value, 4096 ) : -1;
		if ( length < 0 )
			lua_pushstring( L, job.m_default_string );
		else
			lua_pushlstring( L, value, static_cast< std::size_t >( length ) );
		return 1;
	}

	int l_event_get_uint64( lua_State* L )
	{
		event_job_t job = event_job( L, event_get_uint64, luaL_checkstring( L, 2 ) );
		seh_run(
			[]( void* context ) {
				auto* job  = static_cast< event_job_t* >( context );
				job->m_out = event_fn< std::uint64_t ( * )( void*, const key_symbol_t*, std::uint64_t ) >( job )( job->m_event, &job->m_key, 0 );
			},
			&job );
		lua_pushinteger( L, static_cast< lua_Integer >( job.m_out ) );
		return 1;
	}

	/* event:get_player( "userid" ) -> that player's pawn */
	int l_event_get_player( lua_State* L )
	{
		event_job_t job = event_job( L, event_get_pawn, luaL_optstring( L, 2, "userid" ) );
		job.m_out       = 0xFFFFFFFFu;
		seh_run(
			[]( void* context ) {
				auto* job = static_cast< event_job_t* >( context );
				/* slot 18 returns pawn handle via hidden out ptr: ( event, out, key ) */
				std::uint32_t handle = 0xFFFFFFFFu;
				event_fn< std::uint32_t* ( * )( void*, std::uint32_t*, const key_symbol_t* ) >( job )( job->m_event, &handle, &job->m_key );
				job->m_out = handle;
			},
			&job );
		push_entity( L, from_handle( static_cast< std::uint32_t >( job.m_out ) ) );
		return 1;
	}

	/* ---- draw_model ( no cs2 model draw hook feeds it yet ) ---- */

	struct model_ref_t {
		unsigned int m_serial;
	};

	n_lua::draw_model_t* check_draw( lua_State* L )
	{
		const auto* ref = static_cast< const model_ref_t* >( luaL_checkudata( L, 1, k_model_meta ) );
		if ( !n_lua_api::s_draw || ref->m_serial != n_lua_api::s_draw_serial )
			luaL_error( L, "model is only valid inside its draw_model callback" );
		return n_lua_api::s_draw;
	}

	int l_draw_index( lua_State* L )
	{
		n_lua::draw_model_t* draw  = check_draw( L );
		const std::string_view key = luaL_checkstring( L, 2 );

		if ( key == "name" ) lua_pushstring( L, draw->m_name ? draw->m_name : "" );
		else if ( key == "index" ) lua_pushinteger( L, draw->m_index );
		else if ( key == "entity" ) push_entity( L, EntitySystem::GetEntityByIndex( draw->m_index ) );
		else if ( key == "flags" ) lua_pushinteger( L, draw->m_flags );
		else if ( key == "x" || key == "y" || key == "z" ) lua_pushnumber( L, draw->m_origin ? draw->m_origin[ key[ 0 ] - 'x' ] : 0.f );
		else if ( key == "hide" ) lua_pushboolean( L, draw->m_hide );
		else if ( key == "color" ) {
			if ( draw->m_tint )
				lua_pushinteger( L, draw->m_color );
			else
				lua_pushnil( L );
		} else if ( key == "ptr" ) push_address( L, draw->m_info );
		else if ( key == "animate" ) {
			lua_pushstring( L, "model:animate" );
			lua_pushcclosure( L, l_stub, 1 );
		} else lua_pushnil( L );
		return 1;
	}

	int l_draw_newindex( lua_State* L )
	{
		n_lua::draw_model_t* draw  = check_draw( L );
		const std::string_view key = luaL_checkstring( L, 2 );

		if ( key == "hide" ) draw->m_hide = lua_toboolean( L, 3 );
		else if ( key == "color" ) {
			draw->m_tint  = !lua_isnil( L, 3 );
			draw->m_color = draw->m_tint ? static_cast< unsigned int >( luaL_checkinteger( L, 3 ) ) : 0xFFFFFFFFu;
		} else if ( key == "model" ) warn_once( "model.model" );
		else
			return luaL_error( L, "model has no writable field '%s'", std::string( key ).c_str( ) );
		return 0;
	}

	/* ---- registration ---- */

	void new_meta( lua_State* L, const char* name, const luaL_Reg* methods, const luaL_Reg* metamethods, const char* stub_prefix = nullptr,
	               const char* const* stubs = nullptr )
	{
		luaL_newmetatable( L, name );
		if ( metamethods )
			luaL_setfuncs( L, metamethods, 0 );
		if ( methods ) {
			lua_newtable( L );
			luaL_setfuncs( L, methods, 0 );
			set_stubs( L, stub_prefix, stubs );
			lua_setfield( L, -2, "__index" );
		}
		lua_pushstring( L, "locked" );
		lua_setfield( L, -2, "__metatable" );
		lua_pop( L, 1 );
	}

	void add_constants( lua_State* L, const char* name, const std::pair< const char*, lua_Integer >* values, const std::size_t count )
	{
		lua_createtable( L, 0, static_cast< int >( count ) );
		for ( std::size_t i = 0; i < count; i++ ) {
			lua_pushinteger( L, values[ i ].second );
			lua_setfield( L, -2, values[ i ].first );
		}
		lua_setglobal( L, name );
	}
}

void n_lua_api::console_msg( const std::string& text )
{
	using msg_fn         = void( __cdecl* )( const char*, ... );
	static const auto fn = reinterpret_cast< msg_fn >( GetProcAddress( GetModuleHandleA( "tier0.dll" ), "Msg" ) );
	if ( fn )
		fn( "%s\n", text.c_str( ) );
	std::printf( "%s\n", text.c_str( ) );
}

int n_lua_api::traceback( lua_State* L )
{
	const char* message = lua_tostring( L, 1 );
	if ( !message )
		message = luaL_tolstring( L, 1, nullptr );

	luaL_traceback( L, L, message, 1 );
	return 1;
}

const char* n_lua_api::event_name( game_event_t* event )
{
	event_job_t job{ };
	job.m_event       = event;
	job.m_slot        = event_get_name;
	job.m_out_pointer = "";
	seh_run(
		[]( void* context ) {
			auto* job          = static_cast< event_job_t* >( context );
			job->m_out_pointer = event_fn< const char* ( * )( void* ) >( job )( job->m_event );
		},
		&job );
	const char* name = static_cast< const char* >( job.m_out_pointer );
	return name && seh_strlen( name, 256 ) > 0 ? name : "";
}

void n_lua_api::push_cmd( lua_State* L )
{
	lua_newuserdatauv( L, 1, 0 );
	luaL_setmetatable( L, k_cmd_meta );
}

void n_lua_api::push_event( lua_State* L )
{
	lua_newuserdatauv( L, 1, 0 );
	luaL_setmetatable( L, k_event_meta );
}

void n_lua_api::push_draw( lua_State* L )
{
	auto* ref     = static_cast< model_ref_t* >( lua_newuserdatauv( L, sizeof( model_ref_t ), 0 ) );
	ref->m_serial = s_draw_serial;
	luaL_setmetatable( L, k_model_meta );
}

void n_lua_api::begin_paint( )
{
	static double s_last = 0.0;
	const double now     = clock_seconds( );
	s_frametime          = s_last > 0.0 ? now - s_last : 0.0;
	s_last               = now;
	++s_framecount;
	s_queue.clear( );
}

void n_lua_api::end_paint( )
{
	std::lock_guard< std::mutex > lock( s_ready_mutex );
	s_ready.swap( s_queue );
}

void n_lua_api::clear_paint( )
{
	std::lock_guard< std::mutex > lock( s_ready_mutex );
	s_ready.clear( );
}

void n_lua_api::render( ImDrawList* list )
{
	std::lock_guard< std::mutex > lock( s_ready_mutex );
	for ( const draw_t& draw : s_ready )
		draw_one( list, draw );
}

void n_lua_api::open( lua_State* L )
{
	lua_newtable( L );
	lua_setfield( L, LUA_REGISTRYINDEX, "botox.callbacks" );

	/* require( "name" ) -> C:\botox-cs2\lua\lib\name.lua ( lib is not scanned, so modules never show as scripts ) */
	if ( lua_getglobal( L, "package" ) == LUA_TTABLE ) {
		const std::string folder = g_lua.folder( ).string( );
		lua_pushstring( L, ( folder + "\\lib\\?.lua;" + folder + "\\lib\\?\\init.lua" ).c_str( ) );
		lua_setfield( L, -2, "path" );
	}
	lua_pop( L, 1 );

	lua_pushcfunction( L, l_print );
	lua_setglobal( L, "print" );

	lua_pushcfunction( L, l_color );
	lua_setglobal( L, "color" );

	static const luaL_Reg callbacks[ ] = { { "register", l_callbacks_register }, { "unregister", l_callbacks_unregister }, { nullptr, nullptr } };
	add_table( L, "callbacks", callbacks );

	static const luaL_Reg ui[ ] = { { "checkbox", l_ui_checkbox }, { "slider_int", l_ui_slider_int }, { "slider_float", l_ui_slider_float },
		                            { "combo", l_ui_combo },       { "color", l_ui_color },           { "keybind", l_ui_keybind },
		                            { "button", l_ui_button },     { "text", l_ui_text },             { "input", l_ui_input },
		                            { nullptr, nullptr } };
	add_table( L, "ui", ui );

	static const luaL_Reg element_methods[ ] = { { "get", l_element_get },
		                                         { "set", l_element_set },
		                                         { "visible", l_element_visible },
		                                         { "label", l_element_label },
		                                         { nullptr, nullptr } };
	new_meta( L, k_element_meta, element_methods, nullptr );

	static const luaL_Reg render[ ] = { { "screen_size", l_render_screen_size },
		                                { "text", l_render_text },
		                                { "text_size", l_render_text_size },
		                                { "line", l_render_line },
		                                { "rect", l_render_rect },
		                                { "rect_filled", l_render_rect_filled },
		                                { "gradient", l_render_gradient },
		                                { "circle", l_render_circle },
		                                { "circle_filled", l_render_circle_filled },
		                                { "triangle", l_render_triangle },
		                                { "poly", l_render_poly },
		                                { "world_to_screen", l_render_world_to_screen },
		                                { "load_image", l_render_load_image },
		                                { "image", l_render_image },
		                                { nullptr, nullptr } };
	static const char* const render_stubs[ ] = { "blur", nullptr };
	add_table( L, "render", render, render_stubs );

	static const luaL_Reg image_methods[ ] = { { "size", l_image_size }, { nullptr, nullptr } };
	new_meta( L, k_image_meta, image_methods, nullptr );

	static const luaL_Reg entities[ ] = { { "local_player", l_entities_local },
		                                  { "get", l_entities_get },
		                                  { "from_handle", l_entities_from_handle },
		                                  { "highest_index", l_entities_highest_index },
		                                  { "players", l_entities_players },
		                                  { "by_class", l_entities_by_class },
		                                  { nullptr, nullptr } };
	add_table( L, "entities", entities );

	static const luaL_Reg entity_methods[ ] = { { "index", l_entity_index },
		                                        { "ptr", l_entity_ptr },
		                                        { "is_valid", l_entity_is_valid },
		                                        { "is_player", l_entity_is_player },
		                                        { "is_alive", l_entity_is_alive },
		                                        { "is_dormant", l_entity_is_dormant },
		                                        { "is_enemy", l_entity_is_enemy },
		                                        { "team", l_entity_team },
		                                        { "health", l_entity_health },
		                                        { "armor", l_entity_armor },
		                                        { "flags", l_entity_flags },
		                                        { "move_type", l_entity_move_type },
		                                        { "origin", l_entity_origin },
		                                        { "velocity", l_entity_velocity },
		                                        { "eye_position", l_entity_eye_position },
		                                        { "mins_maxs", l_entity_mins_maxs },
		                                        { "class_name", l_entity_class_name },
		                                        { "name", l_entity_name },
		                                        { "weapon", l_entity_weapon },
		                                        { "weapon_id", l_entity_weapon_id },
		                                        { "bone_position", l_entity_bone_position },
		                                        { "get_prop", l_entity_get_prop },
		                                        { "set_prop", l_entity_set_prop },
		                                        { nullptr, nullptr } };
	static const luaL_Reg entity_meta[ ]    = { { "__eq", l_entity_eq }, { "__tostring", l_entity_tostring }, { nullptr, nullptr } };
	static const char* const entity_stubs[ ] = { "class_id", "hitbox_position", "get_datafield", "set_datafield", "animate", "set_model_index", nullptr };
	new_meta( L, k_entity_meta, entity_methods, entity_meta, "entity:", entity_stubs );

	static const luaL_Reg engine[ ] = { { "in_game", l_engine_in_game },
		                                { "connected", l_engine_connected },
		                                { "local_index", l_engine_local_index },
		                                { "max_clients", l_engine_max_clients },
		                                { "view_angles", l_engine_view_angles },
		                                { "player_info", l_engine_player_info },
		                                { "player_for_user_id", l_engine_player_for_user_id },
		                                { "latency", l_engine_latency },
		                                { nullptr, nullptr } };
	static const char* const engine_stubs[ ] = { "exec",         "map_name",       "level_name",      "set_view_angles", "playing_demo",
		                                         "precache_model", "model_sequences", "swap_viewmodel", nullptr };
	add_table( L, "engine", engine, engine_stubs );

	static const luaL_Reg globals[ ] = { { "realtime", l_globals_realtime },   { "curtime", l_globals_curtime },
		                                 { "frametime", l_globals_frametime }, { "absframetime", l_globals_frametime },
		                                 { "tickcount", l_globals_tickcount }, { "tickinterval", l_globals_tickinterval },
		                                 { "framecount", l_globals_framecount }, { "maxclients", l_globals_maxclients },
		                                 { nullptr, nullptr } };
	add_table( L, "globals", globals );

	static const luaL_Reg cvar[ ] = { { "exists", l_cvar_exists },         { "get_int", l_cvar_get_int }, { "get_float", l_cvar_get_float },
		                              { "get_string", l_cvar_get_string }, { "set", l_cvar_set },         { nullptr, nullptr } };
	add_table( L, "cvar", cvar );

#ifdef LUA_HAS_CONFIG
	static const luaL_Reg config[ ] = { { "get", l_config_get },     { "set", l_config_set },   { "type", l_config_type },
		                                { "reset", l_config_reset }, { "list", l_config_list }, { nullptr, nullptr } };
	add_table( L, "config", config );
#else
	static const luaL_Reg config[ ]          = { { nullptr, nullptr } };
	static const char* const config_stubs[ ] = { "get", "set", "type", "reset", "list", nullptr };
	add_table( L, "config", config, config_stubs );
#endif

	static const luaL_Reg trace[ ]          = { { "line", l_trace_line }, { "hull", l_trace_hull }, { nullptr, nullptr } };
	static const char* const trace_stubs[ ] = { "point_contents", nullptr };
	add_table( L, "trace", trace, trace_stubs );

	static const luaL_Reg fx[ ]          = { { nullptr, nullptr } };
	static const char* const fx_stubs[ ] = { "particle", "sparks", nullptr };
	add_table( L, "fx", fx, fx_stubs );

	static const luaL_Reg input[ ] = { { "is_key_down", l_input_is_key_down },
		                               { "mouse_pos", l_input_mouse_pos },
		                               { "menu_open", l_input_menu_open },
		                               { "keys_blocked", l_input_keys_blocked },
		                               { nullptr, nullptr } };
	add_table( L, "input", input );

	static const luaL_Reg mem[ ] = { { "module", l_mem_module },
		                             { "find_pattern", l_mem_find_pattern },
		                             { "interface", l_mem_interface },
		                             { "export", l_mem_export },
		                             { "interfaces", l_mem_interfaces },
		                             { "netvar", l_mem_netvar },
		                             { "read_i8", l_mem_read< std::int8_t > },
		                             { "read_u8", l_mem_read< std::uint8_t > },
		                             { "read_i16", l_mem_read< std::int16_t > },
		                             { "read_u16", l_mem_read< std::uint16_t > },
		                             { "read_i32", l_mem_read< std::int32_t > },
		                             { "read_u32", l_mem_read< std::uint32_t > },
		                             { "read_i64", l_mem_read< std::int64_t > },
		                             { "read_float", l_mem_read< float > },
		                             { "read_double", l_mem_read< double > },
		                             { "read_ptr", l_mem_read< word_t > },
		                             { "read_string", l_mem_read_string },
		                             { "read_bytes", l_mem_read_bytes },
		                             { "write_i8", l_mem_write< std::int8_t > },
		                             { "write_u8", l_mem_write< std::uint8_t > },
		                             { "write_i16", l_mem_write< std::int16_t > },
		                             { "write_u16", l_mem_write< std::uint16_t > },
		                             { "write_i32", l_mem_write< std::int32_t > },
		                             { "write_u32", l_mem_write< std::uint32_t > },
		                             { "write_i64", l_mem_write< std::int64_t > },
		                             { "write_float", l_mem_write< float > },
		                             { "write_double", l_mem_write< double > },
		                             { "write_ptr", l_mem_write< word_t > },
		                             { "write_string", l_mem_write_string },
		                             { "write_bytes", l_mem_write_bytes },
		                             { "vfunc", l_mem_vfunc },
		                             { "call", l_mem_call },
		                             { "alloc", l_mem_alloc },
		                             { "free", l_mem_free },
		                             { "protect", l_mem_protect },
		                             { "f2i", l_mem_f2i },
		                             { "i2f", l_mem_i2f },
		                             { nullptr, nullptr } };
	add_table( L, "mem", mem );

	static const luaL_Reg client[ ]          = { { "log", l_client_log },       { "name", l_client_name },     { "folder", l_client_folder },
		                                         { "unload", l_client_unload }, { nullptr, nullptr } };
	static const char* const client_stubs[ ] = { "chat", nullptr };
	add_table( L, "client", client, client_stubs );

	static const luaL_Reg cmd_meta[ ] = { { "__index", l_cmd_index }, { "__newindex", l_cmd_newindex }, { nullptr, nullptr } };
	new_meta( L, k_cmd_meta, nullptr, cmd_meta );

	static const luaL_Reg event_methods[ ] = { { "name", l_event_name },           { "get_int", l_event_get_int },
		                                       { "get_float", l_event_get_float }, { "get_bool", l_event_get_bool },
		                                       { "get_string", l_event_get_string }, { "get_uint64", l_event_get_uint64 },
		                                       { "get_player", l_event_get_player }, { nullptr, nullptr } };
	new_meta( L, k_event_meta, event_methods, nullptr );

	static const luaL_Reg model_meta[ ] = { { "__index", l_draw_index }, { "__newindex", l_draw_newindex }, { nullptr, nullptr } };
	new_meta( L, k_model_meta, nullptr, model_meta );

	/* cs2 IN_* ( c_user_cmd.h ). walk / bullrush have no cs2 bit */
	static const std::pair< const char*, lua_Integer > buttons[ ] = {
		{ "attack", IN_ATTACK },     { "jump", IN_JUMP },           { "duck", IN_DUCK },           { "forward", IN_FORWARD },
		{ "back", IN_BACK },         { "use", IN_USE },             { "left", IN_LEFT },           { "right", IN_RIGHT },
		{ "moveleft", IN_MOVELEFT }, { "moveright", IN_MOVERIGHT }, { "attack2", IN_SECOND_ATTACK }, { "reload", IN_RELOAD },
		{ "score", static_cast< lua_Integer >( IN_SHOWSCORES ) },   { "speed", IN_SPRINT },        { "walk", 0 },
		{ "zoom", static_cast< lua_Integer >( IN_ZOOM ) },          { "bullrush", 0 },
		{ "lookatweapon", static_cast< lua_Integer >( IN_LOOKATWEAPON ) },
	};
	add_constants( L, "buttons", buttons, std::size( buttons ) );

	static const std::pair< const char*, lua_Integer > flags[ ] = {
		{ "onground", FL_ONGROUND }, { "ducking", FL_DUCKING }, { "animducking", FL_ANIMDUCKING }, { "waterjump", FL_WATERJUMP },
		{ "frozen", FL_FROZEN },     { "inwater", FL_INWATER }, { "fakeclient", FL_FAKECLIENT },   { "godmode", FL_GODMODE },
		{ "partialground", FL_PARTIALGROUND },
	};
	add_constants( L, "flags", flags, std::size( flags ) );

	/* ClientFrameStage_t, same numbers as csgo */
	static const std::pair< const char*, lua_Integer > stages[ ] = {
		{ "start", 0 },         { "net_update_start", 1 }, { "net_update_postdataupdate_start", 2 }, { "net_update_postdataupdate_end", 3 },
		{ "net_update_end", 4 }, { "render_start", 5 },    { "render_end", 6 },
	};
	add_constants( L, "stages", stages, std::size( stages ) );

	static const std::pair< const char*, lua_Integer > fonts[ ] = {
		{ "verdana", 0 }, { "verdana_bold", 1 }, { "tahoma", 2 },           { "tahoma_bold", 3 },      { "icons", 4 },
		{ "indicator", 5 }, { "weapon_icons", 6 }, { "custom_indicator", 100 }, { "custom_esp", 101 }, { "custom_net_graph", 102 },
	};
	add_constants( L, "fonts", fonts, std::size( fonts ) );

	static const std::pair< const char*, lua_Integer > text_flags[ ] = {
		{ "none", text_flag_none }, { "shadow", text_flag_shadow }, { "outline", text_flag_outline } };
	add_constants( L, "text_flags", text_flags, std::size( text_flags ) );

	static const std::pair< const char*, lua_Integer > masks[ ] = {
		{ "all", static_cast< lua_Integer >( MASK_ALL ) },
		{ "solid", static_cast< lua_Integer >( MASK_SOLID ) },
		{ "playersolid", static_cast< lua_Integer >( MASK_PLAYERSOLID ) },
		{ "shot", static_cast< lua_Integer >( MASK_SHOT ) },
	};
	add_constants( L, "masks", masks, std::size( masks ) );
}
