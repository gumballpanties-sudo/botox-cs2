#include "view.h"
#include "../screen/fx.h"

#include <algorithm>
#include <cmath>

/* flip world mirrors at the hud point ( hud_point.cpp, before panorama, csgo order ) so the hud stays readable.
   render thread, inside the imgui frame before RenderDrawData, after f_screen's passes: res spoof crunch */
namespace
{
	const char k_flip_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{return tex2Dpt(s0,float2(1.0-uv.x,uv.y));}";

	/* exact area average along one axis: every low res pixel = mean of the screen px it covers, split px weighted by overlap.
	   c0 = ( source px, target px, source / target, axis 0 = x 1 = y ) */
	const char k_area_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                             "float r=c0.z;float i=floor((c0.w<0.5?uv.x:uv.y)*c0.y);float a=i*r,b=a+r;float3 s=0;float w=0;float j0=floor(a);"
	                             "[loop]for(float j=j0;j<b&&j<j0+256.0;j+=1.0){float o=min(b,j+1.0)-max(a,j);"
	                             "float t=(j+0.5)/c0.x;float2 q=c0.w<0.5?float2(t,uv.y):float2(uv.x,t);"
	                             "s+=tex2Dpt(s0,q).rgb*o;w+=o;}"
	                             "return float4(s/max(w,1e-5),1);}";

	const char k_upscale_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{return float4(tex2Dpt(s0,uv).rgb,1);}";

	/* [ 0 ] hud point ( game view format ), [ 1 ] back buffer: own pair each, else both rebuild every frame */
	n_fx::target_t g_flip_copy[ 2 ]{ }, g_flip_out[ 2 ]{ };
	n_fx::target_t g_columns{ }, g_low{ }, g_spoof_copy{ };
	bool g_preloaded = false;
	/* last hud point mirror: input + overlays mirror while it is recent ( a missed mark must not toggle the hand per frame ) */
	std::atomic< std::uint64_t > g_flip_drawn_ms{ 0 };

	void preload( )
	{
		if ( g_preloaded )
			return;
		g_preloaded = true;
		n_fx::prefetch( k_flip_shader );
		n_fx::prefetch( k_area_shader );
		n_fx::prefetch( k_upscale_shader );
	}

	void target_size( const int screen_width, const int screen_height, int& width, int& height )
	{
		height = std::clamp( GET_VARIABLE( g_variables.m_resolution_spoof_height, int ), 32, std::max( screen_height, 32 ) );
		/* no stretch: the res's line count over the screen's own shape, square pixels */
		const int wanted_width = GET_VARIABLE( g_variables.m_resolution_spoof_stretch, bool ) || screen_height <= 0
		                             ? GET_VARIABLE( g_variables.m_resolution_spoof_width, int )
		                             : static_cast< int >( std::lround( static_cast< float >( height ) * screen_width / screen_height ) );
		width = std::clamp( wanted_width, 32, std::max( screen_width, 32 ) );
	}

	void spoof( n_fx::frame_t& frame )
	{
		ID3D11PixelShader* const area    = n_fx::pixel_shader( k_area_shader );
		ID3D11PixelShader* const upscale = n_fx::pixel_shader( k_upscale_shader );
		if ( !area || !upscale )
			return;

		int width = 0, height = 0;
		target_size( static_cast< int >( frame.m_width ), static_cast< int >( frame.m_height ), width, height );
		if ( width >= static_cast< int >( frame.m_width ) && height >= static_cast< int >( frame.m_height ) )
			return;

		D3D11_TEXTURE2D_DESC desc{ };
		frame.m_back->GetDesc( &desc );
		/* x pass in fp16: 8 bit columns lost +-0.5 lsb before the y pass */
		if ( !g_columns.ensure( frame.m_device, static_cast< UINT >( width ), frame.m_height, DXGI_FORMAT_R16G16B16A16_FLOAT ) ||
		     !g_low.ensure( frame.m_device, static_cast< UINT >( width ), static_cast< UINT >( height ), desc.Format ) )
			return;

		ID3D11ShaderResourceView* const source = n_fx::grab( frame.m_context, frame.m_back, g_spoof_copy );
		if ( !source )
			return;

		const float x_axis[ 4 ] = { static_cast< float >( frame.m_width ), static_cast< float >( width ), static_cast< float >( frame.m_width ) / width, 0.f };
		const float y_axis[ 4 ] = { static_cast< float >( frame.m_height ), static_cast< float >( height ), static_cast< float >( frame.m_height ) / height, 1.f };
		n_fx::draw( area, g_columns.m_rtv, static_cast< UINT >( width ), frame.m_height, { source }, x_axis, 1 );
		n_fx::draw( area, g_low.m_rtv, static_cast< UINT >( width ), static_cast< UINT >( height ), { g_columns.m_srv }, y_axis, 1 );
		n_fx::draw( upscale, frame.m_rtv, frame.m_width, frame.m_height, { g_low.m_srv }, nullptr, 0 );

		static bool announced = false;
		if ( !announced ) {
			announced = true;
			MESSAGE_INFO( "[f_view] resolution spoof: pass reached ( %dx%d -> %ux%u, back buffer format %d )", width, height, frame.m_width, frame.m_height,
			              static_cast< int >( desc.Format ) );
		}
	}
}

void n_view::screen_passes( )
{
	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) ) {
		g_mirroring = false;
		return;
	}

	preload( );

	const bool want_flip  = GET_VARIABLE( g_variables.m_flip_world, bool ) && n_fx::in_game( );
	const bool want_spoof = spoof_enabled( );

	const n_fx::state_guard_t guard( n_fx::context( ) );
	n_fx::frame_t frame{ };
	if ( !n_fx::begin_frame( frame ) ) {
		g_mirroring = false;
		return;
	}

	g_screen_width                        = static_cast< int >( frame.m_width );
	g_screen_height                       = static_cast< int >( frame.m_height );
	g_resolution_spoof.m_screen_width     = static_cast< int >( frame.m_width );
	g_resolution_spoof.m_screen_height    = static_cast< int >( frame.m_height );

	/* no hud point mirror = no image flip, so input stays unmirrored with it */
	const bool mirrored = want_flip && GetTickCount64( ) - g_flip_drawn_ms.load( ) < 250;
	if ( mirrored != g_mirroring.load( ) )
		MESSAGE_INFO( "[f_view] flip world: image mirror %s", mirrored ? "on" : "off" );
	g_mirroring = mirrored;

	if ( want_spoof )
		spoof( frame );

	n_fx::end_frame( frame );
}

void n_view::screen_release( )
{
	std::lock_guard lock( n_fx::g_lock );
	g_mirroring = false;
	for ( int i = 0; i < 2; ++i ) {
		g_flip_copy[ i ].release( );
		g_flip_out[ i ].release( );
	}
	g_columns.release( );
	g_low.release( );
	g_spoof_copy.release( );
}

bool view_flip_wanted( ) { return GET_VARIABLE( g_variables.m_flip_world, bool ) && !n_view::ejecting( ); }

/* render thread, n_fx::g_lock held. own target + copy back: the game's view may be srgb, raw bits stay raw */
bool view_flip_image( n_fx::frame_t& frame, const int slot )
{
	n_fx::target_t& copy = g_flip_copy[ slot ];
	n_fx::target_t& out  = g_flip_out[ slot ];
	preload( );
	ID3D11PixelShader* const shader        = n_fx::pixel_shader( k_flip_shader );
	ID3D11ShaderResourceView* const source = shader ? n_fx::grab( frame.m_context, frame.m_back, copy ) : nullptr;
	if ( !source || !out.ensure( frame.m_device, frame.m_width, frame.m_height, copy.m_format ) )
		return false;
	n_fx::draw( shader, out.m_rtv, frame.m_width, frame.m_height, { source }, nullptr, 0 );
	frame.m_context->CopyResource( frame.m_back, out.m_texture );
	return true;
}

/* hud_point.cpp, finished 3d picture before panorama */
bool view_flip_hud_point( n_fx::frame_t& frame )
{
	if ( !view_flip_wanted( ) || !view_flip_image( frame, 0 ) )
		return false;
	g_flip_drawn_ms = GetTickCount64( );
	return true;
}
