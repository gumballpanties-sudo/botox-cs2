// built + run by msaa_target_test.bat: the real fx.cpp on a WARP device, hud target with aa on
#include <windows.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <wrl/client.h>

#define MESSAGE_INFO( ... ) ( void )0
#define MESSAGE_ERROR( ... ) ( std::printf( __VA_ARGS__ ), std::printf( "\n" ) )
namespace n_console { enum class log_level { WARNING }; }
struct console_stub_t {
	template< n_console::log_level > void print( const char* text ) { std::printf( "%s\n", text ); }
} g_console;
namespace ImGui
{
	struct atlas_t { void* TexID = nullptr; } g_atlas;
	struct io_t { atlas_t* Fonts = &g_atlas; } g_io;
	void* GetCurrentContext( ) { return &g_io; }
	io_t& GetIO( ) { return g_io; }
}

#include "fx_under_test.cpp" // fx.cpp without its imgui / console / utils includes, cut by the bat
#include "../core/features/world/vp_sky_shader.h"

using Microsoft::WRL::ComPtr;
constexpr UINT W = 64, H = 32;

void check( const bool ok, const char* what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what );
	if ( !ok )
		std::exit( 1 );
}

ComPtr< ID3D11Device > dev;
ComPtr< ID3D11DeviceContext > ctx;

ID3D11PixelShader* shader( const std::string& body )
{
	for ( int i = 0; i < 3000; ++i ) {
		if ( ID3D11PixelShader* const ready = n_fx::pixel_shader( body ) )
			return ready;
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	}
	check( false, "shader compiles" );
	return nullptr;
}

ComPtr< ID3D11Texture2D > texture( const DXGI_FORMAT format, const UINT samples, const UINT bind, const D3D11_USAGE usage = D3D11_USAGE_DEFAULT )
{
	D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, format, { samples, 0 }, usage, bind, usage == D3D11_USAGE_STAGING ? D3D11_CPU_ACCESS_READ : 0u };
	ComPtr< ID3D11Texture2D > out;
	check( SUCCEEDED( dev->CreateTexture2D( &d, nullptr, &out ) ), "texture" );
	return out;
}

/* red of pixel ( x, 8 ), 0 .. 255 */
int red( ID3D11Texture2D* source, const UINT x )
{
	const auto single = texture( DXGI_FORMAT_R8G8B8A8_TYPELESS, 1, D3D11_BIND_RENDER_TARGET );
	const auto read   = texture( DXGI_FORMAT_R8G8B8A8_TYPELESS, 1, 0, D3D11_USAGE_STAGING );
	D3D11_TEXTURE2D_DESC d{ };
	source->GetDesc( &d );
	if ( d.SampleDesc.Count > 1 )
		ctx->ResolveSubresource( single.Get( ), 0, source, 0, DXGI_FORMAT_R8G8B8A8_UNORM );
	else
		ctx->CopyResource( single.Get( ), source );
	ctx->CopyResource( read.Get( ), single.Get( ) );
	D3D11_MAPPED_SUBRESOURCE m{ };
	check( SUCCEEDED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ), "readback" );
	const int value = static_cast< const unsigned char* >( m.pData )[ 8 * m.RowPitch + x * 4 ];
	ctx->Unmap( read.Get( ), 0 );
	return value;
}

void hud_target( const DXGI_FORMAT view_as, const UINT samples )
{
	std::printf( "-- target x%u view fmt %d\n", samples, static_cast< int >( view_as ) );
	const auto target = texture( DXGI_FORMAT_R8G8B8A8_TYPELESS, samples, D3D11_BIND_RENDER_TARGET );
	D3D11_RENDER_TARGET_VIEW_DESC vd{ view_as, samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D };
	ComPtr< ID3D11RenderTargetView > raw, game;
	check( SUCCEEDED( dev->CreateRenderTargetView( target.Get( ), &vd, &game ) ), "game view" );
	vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	dev->CreateRenderTargetView( target.Get( ), &vd, &raw );
	const float gray[ 4 ] = { 50.f / 255.f, 0.f, 0.f, 1.f };
	ctx->ClearRenderTargetView( raw.Get( ), gray );

	const std::string invert_body = "float4 main(float2 uv:TEXCOORD0):COLOR0{return float4(1.0-tex2Dpt(s0,uv).rgb,1);}";
	ID3D11PixelShader* const invert = shader( invert_body );

	/* first call only starts the write back shader: the frame may be refused until it is there */
	n_fx::frame_t frame{ };
	bool ok = false;
	for ( int i = 0; i < 500 && !ok; ++i ) {
		frame = { };
		game->AddRef( );
		ok = n_fx::begin_frame( frame, ctx.Get( ), game.Get( ) );
		if ( !ok )
			std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
	}
	check( ok, "hud target accepted" );
	D3D11_TEXTURE2D_DESC d{ };
	frame.m_back->GetDesc( &d );
	check( d.SampleDesc.Count == 1 && frame.m_width == W && frame.m_height == H, "passes see a 1x frame" );

	/* what every pass does: grab, draw into an own target, CopyResource back */
	n_fx::target_t copy{ }, out{ };
	ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, copy );
	check( input && out.ensure( frame.m_device, W, H, copy.m_format ), "grab" );
	n_fx::draw( invert, out.m_rtv, W, H, { input }, nullptr, 0 );
	frame.m_context->CopyResource( frame.m_back, out.m_texture );
	n_fx::end_frame( frame );
	check( !frame.m_back && !frame.m_rtv, "frame released" );

	const int got = red( target.Get( ), 5 );
	std::printf( "     50 -> %d\n", got );
	check( got == 205, "pass lands in the game's target, bits exact" );
	copy.release( );
	out.release( );
}

void sky_edges( )
{
	/* depth x4: left half wall, middle column half covered, right sky */
	const auto depth = texture( DXGI_FORMAT_R32_TYPELESS, 4, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE );
	D3D11_DEPTH_STENCIL_VIEW_DESC dd{ DXGI_FORMAT_D32_FLOAT, D3D11_DSV_DIMENSION_TEXTURE2DMS };
	D3D11_SHADER_RESOURCE_VIEW_DESC sd{ DXGI_FORMAT_R32_FLOAT, D3D11_SRV_DIMENSION_TEXTURE2DMS };
	ComPtr< ID3D11DepthStencilView > dsv;
	ComPtr< ID3D11ShaderResourceView > srv;
	check( SUCCEEDED( dev->CreateDepthStencilView( depth.Get( ), &dd, &dsv ) ) && SUCCEEDED( dev->CreateShaderResourceView( depth.Get( ), &sd, &srv ) ), "x4 depth views" );
	ctx->ClearDepthStencilView( dsv.Get( ), D3D11_CLEAR_DEPTH, 1.f, 0 );
	D3D11_DEPTH_STENCIL_DESC state{ TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_ALWAYS };
	ComPtr< ID3D11DepthStencilState > write;
	dev->CreateDepthStencilState( &state, &write );
	D3D11_RASTERIZER_DESC raster{ D3D11_FILL_SOLID, D3D11_CULL_NONE };
	raster.ScissorEnable = TRUE;
	ComPtr< ID3D11RasterizerState > cut;
	dev->CreateRasterizerState( &raster, &cut );
	const D3D11_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
	const D3D11_RECT wall{ 0, 0, 30, H }, edge{ 30, 0, 34, H };
	ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
	ctx->IASetInputLayout( nullptr );
	ctx->VSSetShader( g_vertex_shader, nullptr, 0 );
	ctx->PSSetShader( nullptr, nullptr, 0 );
	ctx->RSSetViewports( 1, &vp );
	ctx->RSSetState( cut.Get( ) );
	ctx->OMSetDepthStencilState( write.Get( ), 0 );
	ctx->OMSetRenderTargets( 0, nullptr, dsv.Get( ) );
	ctx->RSSetScissorRects( 1, &wall );
	ctx->OMSetBlendState( nullptr, nullptr, 0xffffffff );
	ctx->Draw( 3, 0 );
	ctx->RSSetScissorRects( 1, &edge );
	ctx->OMSetBlendState( nullptr, nullptr, 0x3 );
	ctx->Draw( 3, 0 );
	ctx->OMSetRenderTargets( 0, nullptr, nullptr );

	n_fx::target_t picture{ }, out{ };
	check( picture.ensure( dev.Get( ), W, H, DXGI_FORMAT_R8G8B8A8_TYPELESS ) && out.ensure( dev.Get( ), W, H, DXGI_FORMAT_R8G8B8A8_TYPELESS ), "sky targets" );
	const float wall_color[ 4 ] = { 40.f / 255.f, 0.f, 0.f, 1.f };
	ctx->ClearRenderTargetView( picture.m_rtv, wall_color );

	float rows[ 24 ][ 4 ]{ };
	rows[ 0 ][ 1 ] = 1.f;
	rows[ 1 ][ 2 ] = 1.f / W, rows[ 1 ][ 3 ] = 1.f / H;
	rows[ 2 ][ 2 ] = 1.f; /* every ray straight up */
	rows[ 6 ][ 0 ] = W, rows[ 6 ][ 1 ] = H, rows[ 6 ][ 2 ] = 0.999999f, rows[ 6 ][ 3 ] = 1.f;
	rows[ 7 ][ 0 ] = 1.f;
	rows[ 8 ][ 0 ] = 1.f;
	rows[ 9 ][ 0 ] = 1.f; /* top color red */
	const std::string body = std::string( "#define MS 1\n" ) + n_vp_sky_shader::k_head + n_vp_sky_shader::k_layers + n_vp_sky_shader::k_meteors + n_vp_sky_shader::k_main;
	shader( body.substr( body.find( '\n' ) + 1 ) ); /* 1x twin still compiles */
	n_fx::draw( shader( body ), out.m_rtv, W, H, { picture.m_srv, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, srv.Get( ) }, rows[ 0 ], 24 );
	const int on_wall = red( out.m_texture, 5 ), on_edge = red( out.m_texture, 31 ), on_sky = red( out.m_texture, 60 );
	std::printf( "     wall %d edge %d sky %d\n", on_wall, on_edge, on_sky );
	check( on_wall == 40 && on_sky > 150, "live sky: sky replaced, wall kept" );
	check( std::abs( on_edge - ( on_wall + on_sky ) / 2 ) <= 2, "live sky: half covered pixel = half sky" );
	picture.release( );
	out.release( );
}

int main( )
{
	check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
	const auto font = texture( DXGI_FORMAT_R8G8B8A8_UNORM, 1, D3D11_BIND_SHADER_RESOURCE );
	ComPtr< ID3D11ShaderResourceView > font_view;
	dev->CreateShaderResourceView( font.Get( ), nullptr, &font_view );
	ImGui::g_atlas.TexID = font_view.Get( );
	check( n_fx::acquire( ), "fx device" );

	hud_target( DXGI_FORMAT_R8G8B8A8_UNORM, 1 );
	for ( const UINT samples : { 2u, 4u, 8u } ) {
		UINT quality = 0;
		if ( SUCCEEDED( dev->CheckMultisampleQualityLevels( DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality ) ) && quality ) {
			hud_target( DXGI_FORMAT_R8G8B8A8_UNORM, samples );
			hud_target( DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, samples );
		}
		else
			std::printf( "skip x%u: not on this device\n", samples );
	}
	sky_edges( );

	using n_scene_depth::prefer;
	check( prefer( 1, 5, 0, 0 ) && prefer( 1, 300, 1, 200 ) && !prefer( 1, 100, 1, 200 ), "main depth, aa off: most draws" );
	check( prefer( 4, 50, 1, 300 ) && !prefer( 1, 300, 4, 50 ) && prefer( 4, 200, 4, 50 ), "main depth, aa on: msaa one, ui draws never win" );

	n_fx::release( );
	std::printf( "all good\n" );
}
