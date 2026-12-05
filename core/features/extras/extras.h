#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../menu/menu.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/math/math.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;

/* f_extras fans every hook out to these parts ( extras.cpp ) */
namespace n_extras_media { BOTOX_FEATURE_MODULE_API }
namespace n_extras_web { BOTOX_FEATURE_MODULE_API }
namespace n_extras_chat { BOTOX_FEATURE_MODULE_API }
namespace n_extras_net { BOTOX_FEATURE_MODULE_API }
namespace n_extras_system { BOTOX_FEATURE_MODULE_API }
namespace n_extras_clantag { BOTOX_FEATURE_MODULE_API }

namespace n_extras
{
	/* seconds, monotonic, any thread */
	double now( );
	/* game thread; world.cpp semantics ( style 0 always, 1 hold, 2 toggle ), menu open / unfocused = released */
	bool bind_active( const key_bind_t& bind );
	bool game_focused( );

	/* game thread; schema field by class + name, nullptr when unknown */
	template< class T >
	T* field( void* base, const char* class_name, const char* field_name )
	{
		if ( !base )
			return nullptr;
		const std::uint32_t offset = SchemaManager::GetOffset( class_name, field_name );
		return offset ? reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + offset ) : nullptr;
	}

	/* game thread: true = nothing solid between the local eye and point */
	bool visible_from_eye( const Vector3D& point );

	/* render thread only ( ImGui dx11 backend device / context ) */
	ID3D11Device* device( );
	ID3D11DeviceContext* context( );
	bool create_texture( int width, int height, bool dynamic, const void* bgra, int pitch, ID3D11Texture2D** texture, ID3D11ShaderResourceView** view );
	bool upload_texture( ID3D11Texture2D* texture, int width, int height, const void* bgra, int pitch );

	/* WinHTTP GET, blocking ( worker threads only ). false = transport error or status >= 400 */
	bool http_get( const std::wstring& url, std::string& body, const wchar_t* extra_headers = nullptr, unsigned long* status = nullptr );
	std::wstring widen( const std::string& utf8 );
	std::string narrow( const std::wstring& wide );
	std::string url_encode( const std::string& text );

	/* chat log line ( our console + debug log ), prefix "[f_extras] " */
	void log( const char* format, ... );
}

/* botox network web share ( csgo websurface.h ): m_seq bumps on own place / remove / url change */
struct web_share_t {
	bool m_placed = false;
	float m_pos[ 3 ]{ }, m_normal[ 3 ]{ }, m_right[ 3 ]{ };
	float m_scale = 1.f;
	int m_aspect  = 0;
	unsigned m_seq = 0;
	std::string m_url{ };
	bool m_media  = false;
	float m_time  = 0.f;
	bool m_paused = false;
};
/* game thread, implemented by web.cpp, consumed by net.cpp */
bool Web_ShareGet( web_share_t& out );
bool Web_On( );
bool Web_PeerShow( int sender, const web_share_t& in );
void Web_PeerHide( int sender );
void Web_PeerMedia( int sender, float time, bool paused );
bool Web_BlockFire( );

/* net.cpp, read by the typing bubbles + menu */
bool botox_net_typing( int player_index );
