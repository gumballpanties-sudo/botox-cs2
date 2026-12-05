#include "fx.h"

#include "../../config/console.h"
#include "../../config/variables.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace
{
	constexpr int k_levels = 8;

	const char k_downsample_body[] = "float4 box(Texture2D t,float2 texel,float2 uv){"
	                                 "float2 o=texel*2.0;"
	                                 "float4 c=tex2D(t,uv);"
	                                 "float4 k=tex2Dlod(t,float4(uv.x+o.x,uv.y+o.y,0,0));"
	                                 "k+=tex2Dlod(t,float4(uv.x-o.x,uv.y+o.y,0,0));"
	                                 "k+=tex2Dlod(t,float4(uv.x-o.x,uv.y-o.y,0,0));"
	                                 "k+=tex2Dlod(t,float4(uv.x+o.x,uv.y-o.y,0,0));"
	                                 "return c/5.0+k/5.0;}";

	const char k_upsample_body[] = "float3 tent(Texture2D t,float2 texel,float2 uv){"
	                               "float2 o=texel*1.5;"
	                               "float3 c=tex2D(t,uv).rgb;"
	                               "float3 k=tex2Dlod(t,float4(uv.x-o.x,uv.y-o.y,0,0)).rgb;"
	                               "k+=tex2Dlod(t,float4(uv.x+o.x,uv.y-o.y,0,0)).rgb;"
	                               "k+=tex2Dlod(t,float4(uv.x+o.x,uv.y+o.y,0,0)).rgb;"
	                               "k+=tex2Dlod(t,float4(uv.x-o.x,uv.y+o.y,0,0)).rgb;"
	                               "return c/5.0+k/5.0;}";

	/* c0.zw = per axis tap scale ( aspect ), c0.xy = source texel, c1 = curve / saturation / intensity^3 */
	const char k_prepass_main[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                              "float4 d=box(s0,c0.xy*c0.zw,uv);"
	                              "float w=saturate(dot(d.rgb,float3(0.333,0.333,0.333)));"
	                              "float3 rgb=lerp(float3(w,w,w),d.rgb,c1.y);"
	                              "rgb*=(pow(w,c1.x)*c1.z)/(w+1e-3);"
	                              "return float4(rgb,w);}";

	const char k_downsample_main[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                 "float4 d=box(s0,c0.xy*c0.zw,uv);"
	                                 "d.w=lerp(tex2D(s1,float2(0.5,0.5)).x,d.w,c1.x);"
	                                 "return d;}";

	const char k_adapt_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                              "float a=0.0;"
	                              "[unroll]for(int y=0;y<4;y++){"
	                              "[unroll]for(int x=0;x<4;x++){"
	                              "a+=tex2Dlod(s0,float4((x+0.5)/4.0,(y+0.5)/4.0,0,0)).w;}}"
	                              "a/=16.0;"
	                              "return float4(a,a,a,a);}";

	const char k_upsample_main[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                               "return float4(tent(s0,c0.xy*c0.zw,uv)*c1.x,c1.y);}";

	const char k_combine_main[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                              "float3 bloom=tent(s0,c0.xy*c0.zw,uv)*c1.x;"
	                              "float3 t=min(pow(saturate(tex2D(s1,uv).rgb),c1.w),0.999);"
	                              "float3 col=pow(t/(1.0-t),1.0/c1.w);"
	                              "float adapt=(tex2D(s2,float2(0.5,0.5)).x+1e-3)*8.0;"
	                              "col+=bloom*lerp(1.0,1.0/adapt,c1.y)*c1.z;"
	                              "col=pow(max(0,col),c1.w);"
	                              "col=col/(1.0+col);"
	                              "col=pow(col,1.0/c1.w);"
	                              "return float4(col,1);}";

	enum e_shader : int { shader_prepass, shader_downsample, shader_adapt, shader_upsample, shader_combine, shader_max };

	const std::string& source( const int shader )
	{
		static const std::string sources[ shader_max ] = {
			std::string( k_downsample_body ) + k_prepass_main,
			std::string( k_downsample_body ) + k_downsample_main,
			k_adapt_shader,
			std::string( k_upsample_body ) + k_upsample_main,
			std::string( k_upsample_body ) + k_combine_main,
		};
		return sources[ shader ];
	}

	n_fx::target_t g_levels[ k_levels ]{ };
	n_fx::target_t g_adapt{ };
	UINT g_width = 0, g_height = 0;

	bool build( const n_fx::frame_t& frame )
	{
		if ( g_adapt.m_texture && g_width == frame.m_width && g_height == frame.m_height )
			return true;

		n_bloom::release( );

		for ( int level = 0; level < k_levels; ++level ) {
			const int shift = level < 1 ? 1 : level;
			if ( !g_levels[ level ].ensure( frame.m_device, std::max( frame.m_width >> shift, 1u ), std::max( frame.m_height >> shift, 1u ),
			                                DXGI_FORMAT_R16G16B16A16_FLOAT ) ) {
				g_console.print< n_console::log_level::WARNING >( "bloom: pyramid level creation failed" );
				n_bloom::release( );
				return false;
			}
		}

		if ( !g_adapt.ensure( frame.m_device, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT ) ) {
			g_console.print< n_console::log_level::WARNING >( "bloom: adaptation target creation failed" );
			n_bloom::release( );
			return false;
		}

		const float grey[ 4 ] = { 128.f / 255.f, 128.f / 255.f, 128.f / 255.f, 1.f };
		frame.m_context->ClearRenderTargetView( g_adapt.m_rtv, grey );

		g_width  = frame.m_width;
		g_height = frame.m_height;
		return true;
	}
}

void n_bloom::preload( )
{
	for ( int shader = 0; shader < shader_max; ++shader )
		n_fx::prefetch( source( shader ) );
}

void n_bloom::run( n_fx::frame_t& frame )
{
	if ( !GET_VARIABLE( g_variables.m_bloom, bool ) ) {
		if ( g_adapt.m_texture )
			release( );
		return;
	}

	ID3D11PixelShader* shaders[ shader_max ]{ };
	for ( int shader = 0; shader < shader_max; ++shader )
		if ( !( shaders[ shader ] = n_fx::pixel_shader( source( shader ) ) ) )
			return;

	if ( !build( frame ) )
		return;

	ID3D11ShaderResourceView* const frame_copy = n_fx::grab( frame );
	if ( !frame_copy )
		return;

	/* aspect: + = wide ( y taps shrink ), - = tall ( x taps shrink ). ponytail: ~3x stretch max, anisotropic pyramid if more is wanted */
	const float aspect  = std::clamp( GET_VARIABLE( g_variables.m_bloom_aspect, float ), -1.f, 1.f );
	const float scale_x = 1.f - std::max( -aspect, 0.f );
	const float scale_y = 1.f - std::max( aspect, 0.f );

	const auto draw_level = [ & ]( ID3D11PixelShader* shader, ID3D11RenderTargetView* target, const UINT width, const UINT height, const UINT source_width,
	                               const UINT source_height, std::initializer_list< ID3D11ShaderResourceView* > srvs, const float ( &c1 )[ 4 ],
	                               const n_fx::e_blend blend = n_fx::e_blend::none ) {
		const float block[ 2 ][ 4 ] = { { source_width ? 1.f / static_cast< float >( source_width ) : 0.f,
			                              source_height ? 1.f / static_cast< float >( source_height ) : 0.f, scale_x, scale_y },
			                            { c1[ 0 ], c1[ 1 ], c1[ 2 ], c1[ 3 ] } };
		n_fx::draw( shader, target, width, height, srvs, block[ 0 ], 2, blend );
	};

	float layers[ k_levels ]{ };
	{
		const float centre = 1.f + std::clamp( GET_VARIABLE( g_variables.m_bloom_radius, float ), 0.f, 1.f ) * 6.f;
		for ( int level = 1; level < k_levels; ++level ) {
			const float distance = ( static_cast< float >( level ) - centre ) / 0.6f;
			layers[ level ]      = std::exp( -0.5f * distance * distance ) + 0.05f;
		}
	}

	constexpr float k_adapt_strength = 0.5f;
	constexpr float k_adapt_speed    = 2.f;
	constexpr float k_tonemap        = 4.f;

	{
		const float intensity = std::max( GET_VARIABLE( g_variables.m_bloom_intensity, float ), 0.f );
		const float c1[ 4 ]   = { GET_VARIABLE( g_variables.m_bloom_curve, float ), GET_VARIABLE( g_variables.m_bloom_saturation, float ),
			                      intensity * intensity * intensity, 0.f };
		draw_level( shaders[ shader_prepass ], g_levels[ 0 ].m_rtv, g_levels[ 0 ].m_width, g_levels[ 0 ].m_height, frame.m_width, frame.m_height,
		            { frame_copy }, c1 );
	}

	{
		const float blend = std::clamp( frame.m_delta * k_adapt_speed, 0.f, 1.f );
		for ( int level = 1; level < k_levels; ++level ) {
			const float c1[ 4 ] = { level == k_levels - 1 ? blend : 1.f, 0.f, 0.f, 0.f };
			draw_level( shaders[ shader_downsample ], g_levels[ level ].m_rtv, g_levels[ level ].m_width, g_levels[ level ].m_height,
			            g_levels[ level - 1 ].m_width, g_levels[ level - 1 ].m_height, { g_levels[ level - 1 ].m_srv, g_adapt.m_srv }, c1 );
		}
	}

	{
		const float c1[ 4 ]{ };
		draw_level( shaders[ shader_adapt ], g_adapt.m_rtv, 1, 1, g_levels[ k_levels - 1 ].m_width, g_levels[ k_levels - 1 ].m_height,
		            { g_levels[ k_levels - 1 ].m_srv }, c1 );
	}

	for ( int level = k_levels - 1; level > 1; --level ) {
		const float c1[ 4 ] = { level == k_levels - 1 ? layers[ level ] : 1.f, layers[ level - 1 ], 0.f, 0.f };
		draw_level( shaders[ shader_upsample ], g_levels[ level - 1 ].m_rtv, g_levels[ level - 1 ].m_width, g_levels[ level - 1 ].m_height,
		            g_levels[ level ].m_width, g_levels[ level ].m_height, { g_levels[ level ].m_srv }, c1, n_fx::e_blend::add_src_alpha );
	}

	{
		float sum = 0.f;
		for ( int level = 1; level < k_levels; ++level )
			sum += layers[ level ];

		const float c1[ 4 ] = { 1.f / sum, k_adapt_strength, 1.f, k_tonemap };
		draw_level( shaders[ shader_combine ], frame.m_rtv, frame.m_width, frame.m_height, g_levels[ 1 ].m_width, g_levels[ 1 ].m_height,
		            { g_levels[ 1 ].m_srv, frame_copy, g_adapt.m_srv }, c1 );
	}

	static bool logged_draw = false;
	if ( !std::exchange( logged_draw, true ) )
		g_console.print( "bloom: first pass drawn" );
}

void n_bloom::release( )
{
	for ( auto& level : g_levels )
		level.release( );
	g_adapt.release( );
	g_width = g_height = 0;
}
