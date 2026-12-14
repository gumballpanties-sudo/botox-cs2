#define NOMINMAX
#include "vp_grenadefx.h"
#include "../screen/fx.h"
#include "../../utils/utils.h"
#include "../../menu/menu_deps.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

/* amphs features/world/impl/flash_color.cpp: the flash white is the "FlashbangOverlay" layer, ONE fullscreen draw with
   csgo_flashbang_overlay.vfx ( reads g_tColor 4x4, g_tFlashbangFrame = frozen screenshot, FlashbangAlpha / FlashbangScreenshotAlpha ), no colour
   parameter. its pixel shader is swapped for this draw only, own premultiplied blend: target' = lerp( lerp( target, frame, sa ), tint, oa ).
   oa / sa from the view pawn ( DrawFlashEffect, view.cpp ), frame = the bound srv that is not the 4x4. guard: first draw after the layer and the
   4x4 bound, else untouched */
namespace
{
	const std::string k_ps = "float4 main(float4 pos:SV_Position):SV_Target{float oa=saturate(c0.a);float sa=saturate(c1.x)*c1.y;"
	                         "float2 uv=(pos.xy-c2.xy)*c1.zw;float3 fr=sa>0.0?s0.SampleLevel(fx_linear,uv,0.0).rgb:float3(0.0,0.0,0.0);"
	                         "float3 rgb=c0.rgb*oa+fr*(sa*(1.0-oa));return float4(rgb,1.0-(1.0-oa)*(1.0-sa));}";

	constexpr UINT k_srv_scan  = 8;
	constexpr UINT k_cb_bytes  = 32 * 16; /* n_fx prelude cbuffer: c0..c31 */

	template< class T >
	void safe_release( T*& p )
	{
		if ( p ) {
			p->Release( );
			p = nullptr;
		}
	}

	struct saved_t {
		ID3D11PixelShader* m_ps = nullptr;
		ID3D11ShaderResourceView* m_srv = nullptr;
		ID3D11SamplerState* m_sampler = nullptr;
		ID3D11Buffer* m_cb = nullptr;
		ID3D11BlendState* m_blend = nullptr;
		FLOAT m_factor[ 4 ]{ };
		UINT m_mask = 0;
	};

	struct state_t {
		ID3D11PixelShader* m_ps = nullptr; /* n_fx owns it */
		ID3D11Buffer* m_cb = nullptr;
		ID3D11SamplerState* m_sampler = nullptr;
		ID3D11BlendState* m_blend = nullptr;
		UINT m_blend_mask = D3D11_COLOR_WRITE_ENABLE_ALL;
		bool m_failed = false;

		bool m_want = false;
		float m_tint[ 3 ]{ 1.f, 1.f, 1.f }; /* srgb 0..1 */

		std::atomic< float > m_overlay{ 0.f }, m_screenshot{ 0.f };
		std::atomic< bool > m_byte_scale{ false }; /* pawn alphas in 0..255 ( decided on the first value > 1.5 ) */

		bool m_window = false, m_armed = false;
		saved_t m_saved{ };

		bool m_logged_first = false, m_logged_guard = false, m_logged_scale = false, m_logged_no_layer = false, m_logged_shader = false;
		bool m_dump_layers   = false;
		unsigned m_flashed_frames = 0, m_last_seen = 0;
		std::atomic< unsigned > m_seen_main{ 0 }, m_seen_other{ 0 };
	} g{ };

	float srgb_to_linear( const float c ) { return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f ); }

	bool is_srgb_or_float( const DXGI_FORMAT format )
	{
		switch ( format ) {
		case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
		case DXGI_FORMAT_R16G16B16A16_FLOAT:
		case DXGI_FORMAT_R32G32B32A32_FLOAT:
		case DXGI_FORMAT_R11G11B10_FLOAT: return true;
		default: return false;
		}
	}

	bool ensure_objects( )
	{
		if ( g.m_cb && g.m_sampler )
			return true;
		ID3D11Device* const device = n_fx::device( );
		if ( g.m_failed || !device )
			return false;
		D3D11_BUFFER_DESC bd{ };
		bd.Usage          = D3D11_USAGE_DYNAMIC;
		bd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		bd.ByteWidth      = k_cb_bytes;
		D3D11_SAMPLER_DESC sd{ };
		sd.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sd.MaxLOD         = D3D11_FLOAT32_MAX;
		const bool ok = SUCCEEDED( device->CreateBuffer( &bd, nullptr, &g.m_cb ) ) && SUCCEEDED( device->CreateSamplerState( &sd, &g.m_sampler ) );
		if ( !ok ) {
			safe_release( g.m_cb );
			safe_release( g.m_sampler );
			g.m_failed = true;
			MESSAGE_ERROR( "[vp_grenadefx] flash color d3d objects FAILED" );
		}
		return ok;
	}

	/* premultiplied blend with the game's write mask ( rebuilt when it changes ) */
	bool ensure_blend( const UINT mask )
	{
		if ( g.m_blend && g.m_blend_mask == mask )
			return true;
		safe_release( g.m_blend );
		ID3D11Device* const device = n_fx::device( );
		if ( !device )
			return false;
		D3D11_BLEND_DESC bd{ };
		D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[ 0 ];
		rt.BlendEnable           = TRUE;
		rt.SrcBlend              = D3D11_BLEND_ONE;
		rt.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOp               = D3D11_BLEND_OP_ADD;
		rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
		rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		rt.RenderTargetWriteMask = static_cast< UINT8 >( mask );
		g.m_blend_mask           = mask;
		return SUCCEEDED( device->CreateBlendState( &bd, &g.m_blend ) ) && g.m_blend;
	}

	bool srv_texture( ID3D11ShaderResourceView* srv, D3D11_TEXTURE2D_DESC& out )
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC vd{ };
		srv->GetDesc( &vd );
		if ( vd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D )
			return false;
		ID3D11Resource* resource = nullptr;
		srv->GetResource( &resource );
		ID3D11Texture2D* texture = nullptr;
		const bool ok = resource && SUCCEEDED( resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) ) ) && texture;
		if ( ok )
			texture->GetDesc( &out );
		safe_release( texture );
		safe_release( resource );
		return ok;
	}

	void restore( ID3D11DeviceContext* context )
	{
		saved_t& s = g.m_saved;
		context->PSSetShader( s.m_ps, nullptr, 0 );
		context->PSSetShaderResources( 0, 1, &s.m_srv );
		context->PSSetSamplers( 0, 1, &s.m_sampler );
		context->PSSetConstantBuffers( 0, 1, &s.m_cb );
		context->OMSetBlendState( s.m_blend, s.m_factor, s.m_mask );
		safe_release( s.m_ps );
		safe_release( s.m_srv );
		safe_release( s.m_sampler );
		safe_release( s.m_cb );
		safe_release( s.m_blend );
		g.m_armed = false;
	}

	/* before the overlay draw: guard ( g_tColor 4x4 bound ), find the frame, fill the cbuffer, swap ps / srv / sampler / cb / blend */
	void arm( ID3D11DeviceContext* context )
	{
		ID3D11ShaderResourceView* srvs[ k_srv_scan ]{ };
		context->PSGetShaderResources( 0, k_srv_scan, srvs );
		bool color_tex                  = false;
		ID3D11ShaderResourceView* frame = nullptr;
		D3D11_TEXTURE2D_DESC frame_desc{ };
		for ( ID3D11ShaderResourceView* const srv : srvs ) {
			D3D11_TEXTURE2D_DESC td{ };
			if ( !srv || !srv_texture( srv, td ) )
				continue;
			if ( td.Width <= 4 && td.Height <= 4 )
				color_tex = true;
			else if ( !frame && td.Width >= 64 && td.Height >= 64 && td.SampleDesc.Count == 1 ) {
				frame      = srv;
				frame_desc = td;
			}
		}
		const auto drop = [ & ] {
			for ( ID3D11ShaderResourceView*& v : srvs )
				safe_release( v );
		};

		ID3D11RenderTargetView* rtv = nullptr;
		context->OMGetRenderTargets( 1, &rtv, nullptr );
		D3D11_RENDER_TARGET_VIEW_DESC rd{ };
		if ( rtv )
			rtv->GetDesc( &rd );
		safe_release( rtv );

		if ( !color_tex || !rd.Format ) {
			if ( !g.m_logged_guard ) {
				g.m_logged_guard = true;
				MESSAGE_ERROR( "[vp_grenadefx] flash overlay draw without the 4x4 color texture ( rtv format %u ), not swapped", static_cast< unsigned >( rd.Format ) );
			}
			drop( );
			return;
		}

		D3D11_VIEWPORT vp{ };
		UINT vp_count = 1;
		context->RSGetViewports( &vp_count, &vp );
		if ( !vp_count || vp.Width < 1.f || vp.Height < 1.f ) {
			drop( );
			return;
		}

		/* tint in the target's space: unorm without srgb = gamma value as is */
		const bool linear = is_srgb_or_float( rd.Format );
		float tint[ 3 ]{ };
		for ( int i = 0; i < 3; ++i )
			tint[ i ] = linear ? srgb_to_linear( g.m_tint[ i ] ) : g.m_tint[ i ];
		const float scale = g.m_byte_scale.load( std::memory_order_relaxed ) ? 1.f / 255.f : 1.f;
		const float oa    = std::clamp( g.m_overlay.load( std::memory_order_relaxed ) * scale, 0.f, 1.f );
		const float sa    = std::clamp( g.m_screenshot.load( std::memory_order_relaxed ) * scale, 0.f, 1.f );
		const float k[ 12 ]{ tint[ 0 ], tint[ 1 ], tint[ 2 ], oa, sa, frame ? 1.f : 0.f, 1.f / vp.Width, 1.f / vp.Height, vp.TopLeftX, vp.TopLeftY, 0.f, 0.f };
		D3D11_MAPPED_SUBRESOURCE mapped{ };
		if ( FAILED( context->Map( g.m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) {
			drop( );
			return;
		}
		std::memset( mapped.pData, 0, k_cb_bytes );
		std::memcpy( mapped.pData, k, sizeof( k ) );
		context->Unmap( g.m_cb, 0 );

		saved_t& s = g.m_saved;
		context->OMGetBlendState( &s.m_blend, s.m_factor, &s.m_mask );
		UINT write_mask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if ( s.m_blend ) {
			D3D11_BLEND_DESC bd{ };
			s.m_blend->GetDesc( &bd );
			write_mask = bd.RenderTarget[ 0 ].RenderTargetWriteMask;
		}
		if ( !ensure_blend( write_mask ) ) {
			safe_release( s.m_blend );
			drop( );
			return;
		}
		context->PSGetShader( &s.m_ps, nullptr, nullptr );
		s.m_srv    = srvs[ 0 ]; /* slot 0 keeps its ref until restore */
		srvs[ 0 ]  = nullptr;
		context->PSGetSamplers( 0, 1, &s.m_sampler );
		context->PSGetConstantBuffers( 0, 1, &s.m_cb );

		context->PSSetShader( g.m_ps, nullptr, 0 );
		context->PSSetShaderResources( 0, 1, &frame );
		context->PSSetSamplers( 0, 1, &g.m_sampler );
		context->PSSetConstantBuffers( 0, 1, &g.m_cb );
		context->OMSetBlendState( g.m_blend, s.m_factor, s.m_mask );
		g.m_armed = true;

		if ( !g.m_logged_first ) {
			g.m_logged_first = true;
			MESSAGE_INFO( "[vp_grenadefx] flash color first overlay swap: rtv format %u ( %s ), viewport %.0fx%.0f, frame %ux%u fmt %u, write mask 0x%x, oa %.2f sa %.2f",
			              static_cast< unsigned >( rd.Format ), linear ? "linear" : "gamma", vp.Width, vp.Height, frame_desc.Width, frame_desc.Height,
			              static_cast< unsigned >( frame_desc.Format ), write_mask, oa, sa );
		}
		drop( );
	}
}

bool n_vp_grenadefx::flash_color::is_overlay_layer( const char* name ) { return !std::memcmp( name, "FlashbangOverlay", sizeof( "FlashbangOverlay" ) ); }

void n_vp_grenadefx::flash_color::preload( ) { n_fx::prefetch( k_ps ); }

void n_vp_grenadefx::flash_color::set_alphas( float overlay, float screenshot )
{
	if ( !std::isfinite( overlay ) )
		overlay = 0.f;
	if ( !std::isfinite( screenshot ) )
		screenshot = 0.f;
	/* 0..1 or 0..255: the overlay starts at its peak, so the first value > 1.5 decides */
	if ( ( overlay > 1.5f || screenshot > 1.5f ) && !g.m_byte_scale.load( std::memory_order_relaxed ) )
		g.m_byte_scale.store( true, std::memory_order_relaxed );
	g.m_overlay.store( overlay, std::memory_order_relaxed );
	g.m_screenshot.store( screenshot, std::memory_order_relaxed );
}

void n_vp_grenadefx::flash_color::note_layer_view( const bool main ) { ( main ? g.m_seen_main : g.m_seen_other ).fetch_add( 1, std::memory_order_relaxed ); }

bool n_vp_grenadefx::flash_color::wants_layer_dump( ) { return g.m_dump_layers; }

void n_vp_grenadefx::flash_color::on_present( )
{
	/* the window never crosses a frame; armed without its draw = state back */
	g.m_window = false;
	if ( g.m_armed && n_fx::context( ) )
		restore( n_fx::context( ) );

	/* alpha = how much of the colour goes over the white ( like the smoke ) */
	const c_color c      = GET_VARIABLE( g_variables.m_vp_grenadefx_flash_color, c_color );
	const float strength = c[ 3 ] / 255.f;
	for ( int i = 0; i < 3; ++i )
		g.m_tint[ i ] = 1.f + ( c[ i ] / 255.f - 1.f ) * strength;

	/* remove flash at 0 % skips the overlay draw: nothing to colour */
	const bool removed = GET_VARIABLE( g_variables.m_remove_flash, bool ) && GET_VARIABLE( g_variables.m_remove_flash_opacity, float ) <= 0.f;
	const bool want    = GET_VARIABLE( g_variables.m_vp_grenadefx_flash, bool ) && !removed;
	if ( want ) {
		g.m_ps = n_fx::pixel_shader( k_ps );
		ensure_objects( );
	}
	g.m_want = want && g.m_ps && g.m_cb && g.m_sampler;
	if ( g.m_want && !g.m_logged_shader ) {
		g.m_logged_shader = true;
		MESSAGE_INFO( "[vp_grenadefx] flash color shader ready" );
	}

	/* blind ( raw alpha > 0 ) and no FlashbangOverlay recorded for 240 frames -> dump the main view's layer list once */
	const float raw      = g.m_overlay.load( std::memory_order_relaxed );
	const unsigned seen  = g.m_seen_main.load( std::memory_order_relaxed ) + g.m_seen_other.load( std::memory_order_relaxed );
	g.m_dump_layers      = false;
	if ( g.m_want && raw > 0.f && seen == g.m_last_seen ) {
		if ( ++g.m_flashed_frames == 240 && !g.m_logged_no_layer ) {
			g.m_logged_no_layer = true;
			g.m_dump_layers     = true;
			MESSAGE_ERROR( "[vp_grenadefx] flashed ( raw overlay %.2f, screenshot %.2f ) but no FlashbangOverlay layer recorded", raw,
			               g.m_screenshot.load( std::memory_order_relaxed ) );
		}
	}
	else
		g.m_flashed_frames = 0;
	g.m_last_seen = seen;
	if ( g.m_byte_scale.load( std::memory_order_relaxed ) && !g.m_logged_scale ) {
		g.m_logged_scale = true;
		MESSAGE_INFO( "[vp_grenadefx] pawn flash alphas are 0..255 ( raw %.1f )", raw );
	}
}

bool n_vp_grenadefx::flash_color::wants( ) { return g.m_want; }

void n_vp_grenadefx::flash_color::on_layer( const bool overlay ) { g.m_window = overlay && g.m_want; }

void n_vp_grenadefx::flash_color::before_draw( ID3D11DeviceContext* context )
{
	if ( !g.m_want || !g.m_window || g.m_armed || n_fx::g_dead || context != n_fx::context( ) )
		return;
	g.m_window = false; /* the layer's first draw only */
	arm( context );
}

void n_vp_grenadefx::flash_color::after_draw( ID3D11DeviceContext* context )
{
	if ( g.m_armed && context == n_fx::context( ) )
		restore( context );
}

/* unload thread: refs only, the context belongs to the render thread ( every armed swap was put back by its after_draw ) */
void n_vp_grenadefx::flash_color::release( )
{
	saved_t& s = g.m_saved;
	safe_release( s.m_ps );
	safe_release( s.m_srv );
	safe_release( s.m_sampler );
	safe_release( s.m_cb );
	safe_release( s.m_blend );
	g.m_armed = false;
	safe_release( g.m_cb );
	safe_release( g.m_sampler );
	safe_release( g.m_blend );
	g.m_ps     = nullptr;
	g.m_want   = g.m_window = false;
	g.m_failed = false;
}
