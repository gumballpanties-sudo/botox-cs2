#include "extras.h"

#include <cstdarg>
#include <cstdio>
#include <d3d11.h>
#include <winhttp.h>

#include "../../utils/perf.h"

#pragma comment( lib, "winhttp.lib" )

#define BOTOX_EXTRAS_CALL( ns, call )   \
	{                                   \
		PERF_SCOPE( "  " #ns "::" #call ); \
		ns::call;                       \
	}
#define BOTOX_EXTRAS_FOR_EACH( call )                 \
	BOTOX_EXTRAS_CALL( n_extras_system, call )        \
	BOTOX_EXTRAS_CALL( n_extras_media, call )         \
	BOTOX_EXTRAS_CALL( n_extras_web, call )           \
	BOTOX_EXTRAS_CALL( n_extras_chat, call )          \
	BOTOX_EXTRAS_CALL( n_extras_net, call )           \
	BOTOX_EXTRAS_CALL( n_extras_clantag, call )

void f_extras::setup( ) { BOTOX_EXTRAS_FOR_EACH( setup( ) ) }
void f_extras::shutdown( ) { BOTOX_EXTRAS_FOR_EACH( shutdown( ) ) }
void f_extras::on_frame_stage( int stage ) { BOTOX_EXTRAS_FOR_EACH( on_frame_stage( stage ) ) }
void f_extras::on_override_view( CViewSetup* setup ) { BOTOX_EXTRAS_FOR_EACH( on_override_view( setup ) ) }
void f_extras::on_paint( ) { BOTOX_EXTRAS_FOR_EACH( on_paint( ) ) }
void f_extras::on_render( ImDrawList* list ) { BOTOX_EXTRAS_FOR_EACH( on_render( list ) ) }
void f_extras::on_create_move( CUserCmd* cmd ) { BOTOX_EXTRAS_FOR_EACH( on_create_move( cmd ) ) }
void f_extras::on_event( void* event, const char* name ) { BOTOX_EXTRAS_FOR_EACH( on_event( event, name ) ) }
void f_extras::on_level_init( const char* map ) { BOTOX_EXTRAS_FOR_EACH( on_level_init( map ) ) }
void f_extras::on_level_shutdown( ) { BOTOX_EXTRAS_FOR_EACH( on_level_shutdown( ) ) }

double n_extras::now( )
{
	static LARGE_INTEGER frequency{ };
	if ( !frequency.QuadPart )
		QueryPerformanceFrequency( &frequency );
	LARGE_INTEGER counter{ };
	QueryPerformanceCounter( &counter );
	return static_cast< double >( counter.QuadPart ) / static_cast< double >( frequency.QuadPart );
}

bool n_extras::game_focused( )
{
	DWORD process = 0;
	GetWindowThreadProcessId( GetForegroundWindow( ), &process );
	return process == GetCurrentProcessId( );
}

bool n_extras::bind_active( const key_bind_t& bind )
{
	const bool focused = game_focused( );
	const bool blocked = g_menu.m_opened || !focused;
	const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

	switch ( bind.m_key_style ) {
	case 0: return !g_menu.m_opened;
	case 1: return down( bind.m_key ) && !blocked;
	case 2: {
		/* ponytail: polled edge, a press + release between two calls is missed */
		static std::unordered_map< const key_bind_t*, std::pair< bool, bool > > s_state;
		auto& [ was_down, on ] = s_state[ &bind ];
		const bool is_down     = down( bind.m_key );
		if ( was_down && !is_down && !blocked )
			on = !on;
		was_down = is_down;
		return on;
	}
	default: return false;
	}
}

bool n_extras::visible_from_eye( const Vector3D& point )
{
	C_CSPlayerPawn* const pawn = C_CSPlayerPawn::GetLocalPlayer( );
	if ( !pawn )
		return false;
	const Vector3D eye = pawn->GetEyePosition( );

	CRay ray{ };
	CTraceFilter filter{ pawn, MASK_SHOT, 3, 15 };
	CGameTrace trace{ };
	__try {
		if ( !TraceManager::TraceShape( eye, point, &ray, &filter, &trace ) )
			return false;
	} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		return false;
	}
	return trace.Fraction >= 0.97f;
}

ID3D11Device* n_extras::device( )
{
	/* hazard: ImGui_ImplDX11_Data ( ext/imgui/imgui_impl_dx11.cpp ) starts with device, context */
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? static_cast< ID3D11Device** >( backend )[ 0 ] : nullptr;
}

ID3D11DeviceContext* n_extras::context( )
{
	void* const backend = ImGui::GetCurrentContext( ) ? ImGui::GetIO( ).BackendRendererUserData : nullptr;
	return backend ? reinterpret_cast< ID3D11DeviceContext** >( backend )[ 1 ] : nullptr;
}

bool n_extras::create_texture( const int width, const int height, const bool dynamic, const void* bgra, const int pitch, ID3D11Texture2D** texture,
                               ID3D11ShaderResourceView** view )
{
	*texture = nullptr;
	*view    = nullptr;
	ID3D11Device* const dev = device( );
	if ( !dev || width <= 0 || height <= 0 )
		return false;

	D3D11_TEXTURE2D_DESC desc{ };
	desc.Width            = static_cast< UINT >( width );
	desc.Height           = static_cast< UINT >( height );
	desc.MipLevels        = 1;
	desc.ArraySize        = 1;
	desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage            = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags   = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;

	const D3D11_SUBRESOURCE_DATA data{ bgra, static_cast< UINT >( pitch ), 0 };
	if ( FAILED( dev->CreateTexture2D( &desc, bgra ? &data : nullptr, texture ) ) || !*texture ) {
		*texture = nullptr;
		return false;
	}
	if ( FAILED( dev->CreateShaderResourceView( *texture, nullptr, view ) ) || !*view ) {
		( *texture )->Release( );
		*texture = nullptr;
		*view    = nullptr;
		return false;
	}
	return true;
}

bool n_extras::upload_texture( ID3D11Texture2D* texture, const int width, const int height, const void* bgra, const int pitch )
{
	ID3D11DeviceContext* const ctx = context( );
	D3D11_MAPPED_SUBRESOURCE mapped{ };
	if ( !ctx || !texture || !bgra || FAILED( ctx->Map( texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
		return false;
	for ( int y = 0; y < height; y++ )
		std::memcpy( static_cast< BYTE* >( mapped.pData ) + static_cast< std::size_t >( y ) * mapped.RowPitch,
		             static_cast< const BYTE* >( bgra ) + static_cast< std::size_t >( y ) * pitch, static_cast< std::size_t >( width ) * 4 );
	ctx->Unmap( texture, 0 );
	return true;
}

std::wstring n_extras::widen( const std::string& utf8 )
{
	if ( utf8.empty( ) )
		return { };
	const int size = MultiByteToWideChar( CP_UTF8, 0, utf8.data( ), static_cast< int >( utf8.size( ) ), nullptr, 0 );
	std::wstring out( static_cast< std::size_t >( size > 0 ? size : 0 ), L'\0' );
	if ( size > 0 )
		MultiByteToWideChar( CP_UTF8, 0, utf8.data( ), static_cast< int >( utf8.size( ) ), out.data( ), size );
	return out;
}

std::string n_extras::narrow( const std::wstring& wide )
{
	if ( wide.empty( ) )
		return { };
	const int size = WideCharToMultiByte( CP_UTF8, 0, wide.data( ), static_cast< int >( wide.size( ) ), nullptr, 0, nullptr, nullptr );
	std::string out( static_cast< std::size_t >( size > 0 ? size : 0 ), '\0' );
	if ( size > 0 )
		WideCharToMultiByte( CP_UTF8, 0, wide.data( ), static_cast< int >( wide.size( ) ), out.data( ), size, nullptr, nullptr );
	return out;
}

std::string n_extras::url_encode( const std::string& text )
{
	static constexpr char k_hex[] = "0123456789ABCDEF";
	std::string out;
	out.reserve( text.size( ) * 3 );
	for ( const unsigned char c : text ) {
		if ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '-' || c == '_' || c == '.' || c == '~' )
			out += static_cast< char >( c );
		else {
			out += '%';
			out += k_hex[ c >> 4 ];
			out += k_hex[ c & 15 ];
		}
	}
	return out;
}

bool n_extras::http_get( const std::wstring& url, std::string& body, const wchar_t* extra_headers, unsigned long* status_out )
{
	body.clear( );
	URL_COMPONENTS parts{ };
	parts.dwStructSize = sizeof( parts );
	wchar_t host[ 256 ]{ }, path[ 4096 ]{ };
	parts.lpszHostName     = host;
	parts.dwHostNameLength = static_cast< DWORD >( std::size( host ) );
	parts.lpszUrlPath      = path;
	parts.dwUrlPathLength  = static_cast< DWORD >( std::size( path ) );
	wchar_t extra[ 4096 ]{ };
	parts.lpszExtraInfo     = extra;
	parts.dwExtraInfoLength = static_cast< DWORD >( std::size( extra ) );
	if ( !WinHttpCrackUrl( url.c_str( ), 0, 0, &parts ) )
		return false;

	const HINTERNET session = WinHttpOpen( L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
	if ( !session )
		return false;
	WinHttpSetTimeouts( session, 5000, 5000, 8000, 8000 );

	bool ok = false;
	DWORD status = 0;
	if ( const HINTERNET connect = WinHttpConnect( session, host, parts.nPort, 0 ) ) {
		const std::wstring object = std::wstring( path ) + extra;
		if ( const HINTERNET request = WinHttpOpenRequest( connect, L"GET", object.c_str( ), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		                                                   parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0 ) ) {
			DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
			WinHttpSetOption( request, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof( decompress ) );
			if ( WinHttpSendRequest( request, extra_headers ? extra_headers : WINHTTP_NO_ADDITIONAL_HEADERS, extra_headers ? static_cast< DWORD >( -1L ) : 0,
			                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0 ) &&
			     WinHttpReceiveResponse( request, nullptr ) ) {
				DWORD size = sizeof( status );
				WinHttpQueryHeaders( request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
				                     WINHTTP_NO_HEADER_INDEX );
				for ( DWORD available = 0; WinHttpQueryDataAvailable( request, &available ) && available; ) {
					const std::size_t at = body.size( );
					body.resize( at + available );
					DWORD read = 0;
					if ( !WinHttpReadData( request, body.data( ) + at, available, &read ) )
						break;
					body.resize( at + read );
					if ( body.size( ) > 32u * 1024u * 1024u )
						break;
				}
				ok = status && status < 400;
			}
			WinHttpCloseHandle( request );
		}
		WinHttpCloseHandle( connect );
	}
	WinHttpCloseHandle( session );
	if ( status_out )
		*status_out = status;
	return ok;
}

void n_extras::log( const char* format, ... )
{
	char buffer[ 1024 ];
	va_list args;
	va_start( args, format );
	vsnprintf_s( buffer, sizeof( buffer ), _TRUNCATE, format, args );
	va_end( args );
	MESSAGE_INFO( "[f_extras] %s", buffer );
}
