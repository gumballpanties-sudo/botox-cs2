#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>

#include "../../schema/schema.h"

class CCSPlayerController;

namespace n_misc_impl
{
	/* game thread only. cache key = field name literal: never reuse one name under two classes */
	template< class T >
	T* field( void* base, const char* cls, const char* name )
	{
		static std::unordered_map< const void*, uint32_t > cache;
		if ( !base )
			return nullptr;
		const auto [ it, fresh ] = cache.try_emplace( name, 0u );
		if ( fresh )
			it->second = SchemaManager::GetOffset( cls, name );
		return it->second ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + it->second ) : nullptr;
	}

	/* game thread only: Source2EngineToClient001 vtable[51] ExecuteClientCmd */
	void exec_now( const char* command );
	/* entity 1..64 if it is a CCSPlayerController */
	CCSPlayerController* controller( int index );
	bool player_list_revive( int index );

	void names_frame( );
	void names_restore( );
	/* game thread: the game's "player_name" ui event for player slot ( controller entindex - 1 ), scoreboard / killfeed re-read it */
	void player_ui_refresh( int slot );
	void names_shutdown( );

	void server_browser_frame( );
	void server_browser_release( );

	void discord_rpc_start( );
	void discord_rpc_stop( );
	void discord_rpc_frame( const std::string& map );

	/* render thread, imgui window */
	void team_damage_render( );
}
