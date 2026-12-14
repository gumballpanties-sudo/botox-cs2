#define NOMINMAX
#include "inner_glow.h"
#include "inner_glow_vtex.h"
#include "../screen/draw_hook.h"
#include "../screen/fx.h"
#include "../../config/variables.h"
#include "../../utils/utils.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace
{
	/* ---- csgo player_stencil.cpp shaders, ps_3_0 -> ps_5_0 through the fx prelude ( tex2Dlod = SampleLevel, texel centres = point ).
	        mask r = visible class, g = occluded. csgo held one stencil ref a pixel: where both classes drew, visible wins ---- */
#define IG_GAUSS_FN                                                                                                                  \
	"float3 gauss(float2 uv,float2 o,float3 m){"                                                                                    \
	"float k=-6.125/(c7.z*c7.z);"                                                                                                   \
	"float3 s=m;"                                                                                                                   \
	"float n=1.0;"                                                                                                                  \
	"[loop] for(int i=1;i<=32;i++){"                                                                                                \
	"float fi=(float)i;"                                                                                                            \
	"if(fi>=c7.z+1.0)break;"                                                                                                        \
	"float w=exp(fi*fi*k);"                                                                                                         \
	"s+=w*(fetch(uv+o*fi)+fetch(uv-o*fi));"                                                                                         \
	"n+=2.0*w;}"                                                                                                                    \
	"return s/n;}"

#define IG_COVER_FN "float cover(float2 uv){return saturate(dot(tex2Dlod(s1,float4(uv,0,0)).rgb,1.0));}"

	// Erode each mask with a round footprint. Feather the outer texel for fractional radii.
	const char k_erode_shader[] = R"(
		float2 maskAt(int2 pixel) {
			if (c6.x > 0) {
				float2 uv = (float2(pixel) + 0.5) * c0.xy;
				if (any(uv < 0) || any(uv >= 1)) return 0;
				return float2(tex2Dlod(s0, float4(uv, 0, 0)).a, 0);
			}
			float2 mask = s0.Load(int3(pixel, 0)).rg;
			return float2(mask.r, mask.g * (1.0 - mask.r));
		}
		float4 main(float4 position : SV_Position) : SV_Target {
			int2 pixel = int2(position.xy);
			float2 center = maskAt(pixel);
			if (!any(center)) return 0;
			float radius = min(c7.z * 0.30, 4.5);
			int reach = int(ceil(radius + 0.5)) - 1;
			float2 core = center;
			[loop] for (int y = -reach; y <= reach && any(core); ++y) {
				[loop] for (int x = -reach; x <= reach; ++x) {
					float weight = saturate(radius + 0.5 - length(float2(x, y)));
					if (weight > 0) {
						float2 neighbor = maskAt(pixel + int2(x, y));
						core = min(core, lerp(center, neighbor, weight));
					}
				}
			}
			// A dim base keeps sub-radius details in the blurred result.
			return float4(lerp(core, center, 0.12), 0, 1);
		}
	)";

	/* box mode 1/2: mask -> horizontal gauss ( csgo k_blur_shader ), at mask res */
	const char k_blur_shader[] = "float3 fetch(float2 uv){float2 m=tex2Dlod(s0,float4(uv,0,0)).rg;if(c7.w==0)m.g*=1.0-m.r;return float3(m,0);}" IG_GAUSS_FN
	                             "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                             "return float4(gauss(uv,float2(c0.x,0),fetch(uv)),1);}";

	/* box mode 2/2: vertical gauss + csgo k_inner_shader onto the back buffer. c1 = back buffer uv -> mask uv ( scene viewport ).
	   silhouette: additive core, eroded edge b = 0.5 so 0.35 stays inside the model. preview ( c6.x ) = alpha blended image: rgb / a */
	const char k_inner_shader[] = "float3 fetch(float2 uv){return tex2Dlod(s0,float4(uv,0,0)).rgb;}" IG_GAUSS_FN IG_COVER_FN
	                              "float4 main(float2 suv:TEXCOORD0):COLOR0{"
	                              "float2 uv=c1.xy+suv*c1.zw;"
	                              "float3 b=gauss(uv,float2(0,c0.y),fetch(uv));"
	                              "if(c7.w>0){"
	                              "if(c6.x>0 && suv.x>=c6.y)b.rg=b.gr;"
	                              "float2 g=smoothstep(0.35,1.0,b.rg);"
	                              "g*=g*float2(c10.a,c11.a)*c7.x;"
	                              "float3 col=c10.rgb*g.x+c11.rgb*g.y;"
	                              "if(c6.x>0){float a=saturate(max(col.r,max(col.g,col.b)));return float4(col/max(a,1e-5),a);}"
	                              "return float4(col,1);}"
	                              "float e=smoothstep(0.5,1.0,b.x+b.y)*cover(uv)*c7.x/max(b.x+b.y,1e-5);"
	                              "return float4((c10.rgb*c10.a*b.x+c11.rgb*c11.a*b.y)*e,1);}";

	/* bones mode 1/2: csgo k_capsule_shader. one quad per hitbox capsule, gaussian of the distance to the segment ( sigma lerped along it )
	   x mask, MAX blend = union. SV_Position = pixel centre ( csgo VPOS + 0.5 ), r.zw = 1 / mask size */
	const char k_capsule_shader[] = "float4 main(float4 v:SV_Position,float4 s:TEXCOORD0,float4 r:TEXCOORD1):COLOR0{"
	                                "float2 p=v.xy;"
	                                "float2 e=s.zw-s.xy;"
	                                "float t=saturate(dot(p-s.xy,e)/max(dot(e,e),1e-4));"
	                                "float q=length(p-s.xy-e*t)/lerp(r.x,r.y,t);"
	                                "float3 m=tex2Dlod(s0,float4(p*r.zw,0,0)).rgb;"
	                                "return float4(exp(-0.5*q*q)*float2(m.r,m.g*(1.0-m.r)),0,0);}";

	/* bones mode 2/2: csgo k_bone_shader onto the back buffer */
	const char k_bone_shader[] = "float4 main(float2 suv:TEXCOORD0):COLOR0{"
	                             "float2 b=tex2Dlod(s0,float4(c1.xy+suv*c1.zw,0,0)).rg*c7.x;"
	                             "return float4(c10.rgb*c10.a*b.x+c11.rgb*c11.a*b.y,1);}";

	const char k_capsule_vs[] = "void main(float2 p:POSITION,float4 s:TEXCOORD0,float4 r:TEXCOORD1,out float4 pos:SV_Position,out float4 os:TEXCOORD0,"
	                            "out float4 orr:TEXCOORD1){pos=float4(p.x*r.z*2.0-1.0,1.0-p.y*r.w*2.0,0,1);os=s;orr=r;}";

	// capture: no inputs = links behind any game vertex shader
	const char k_mark_ps[] = "float4 main():SV_Target{return 1;}";

	constexpr float k_min_glow_radius = 2.f;
	constexpr float k_max_glow_radius = 30.f;

	constexpr char k_mark_path[ 2 ][ 40 ] = { "materials/botox/ig_mark_vis.vtex", "materials/botox/ig_mark_occ.vtex" };

	/* ---- game thread -> render thread ---- */
	struct projected_t {
		float m_a[ 2 ], m_b[ 2 ], m_sigma[ 2 ]; // ndc, sigma in ndc y units
	};

	struct settings_t {
		bool m_on    = false;
		bool m_model = true;
		bool m_bones = true;
		float m_size = 12.f, m_intensity = 1.5f;
		float m_visible[ 4 ]{ }, m_occluded[ 4 ]{ };
		int m_targets[ 2 ]{ };
		std::vector< projected_t > m_capsules;
	};

	std::mutex g_settings_lock;
	settings_t g_settings{ };

	/* ---- render side ---- */
	std::atomic< int > g_install{ 0 }; // 0 not tried, 1 hooked, -1 failed
	std::atomic< bool > g_active{ false };
	std::atomic< bool > g_scan{ false };

	/* learned marker view + the pixel shader drawing it ( own refs ) + its ps slot. both must match: d3d11 keeps stale bindings, a later
	   draw whose shader ignores that slot still has the marker bound. hooks only compare pointers, never deref them */
	struct mark_t {
		std::atomic< ID3D11ShaderResourceView* > m_srv{ nullptr };
		std::atomic< ID3D11PixelShader* > m_ps{ nullptr };
		std::atomic< UINT > m_slot{ 0 };
		std::atomic< int > m_hits{ 0 };
		std::atomic< bool > m_failed{ false }; // scan window spent, never seen: chams keeps the core mat
		int m_scan_frames = 0, m_idle_frames = 0;
	};
	mark_t g_mark[ 2 ]{ };

	ID3D11Device* g_device           = nullptr;
	ID3D11PixelShader* g_mark_ps     = nullptr;
	ID3D11BlendState* g_mark_blend[ 2 ]{ }; // write r / g only
	ID3D11VertexShader* g_capsule_vs = nullptr;
	ID3D11InputLayout* g_capsule_layout = nullptr;
	ID3D11BlendState* g_max_blend    = nullptr;
	ID3D11RasterizerState* g_raster  = nullptr;
	ID3D11DepthStencilState* g_no_depth = nullptr;
	ID3D11SamplerState* g_linear     = nullptr;
	ID3D11Buffer* g_capsule_vb       = nullptr;
	UINT g_capsule_vb_size           = 0;

	/* mask = scene depth's size + sample count ( bound beside it ). guarded by g_mask_lock: hooks capture from any recording thread */
	struct mask_t {
		ID3D11Texture2D* m_texture      = nullptr;
		ID3D11RenderTargetView* m_rtv   = nullptr;
		ID3D11Texture2D* m_resolved     = nullptr; // 1x ( own ref of m_texture when not msaa )
		ID3D11ShaderResourceView* m_srv = nullptr;
		UINT m_width = 0, m_height = 0, m_samples = 0, m_quality = 0;
		D3D11_VIEWPORT m_viewport{ };
	};

	std::mutex g_mask_lock;
	mask_t g_mask{ };
	UINT g_failed_desc[ 4 ]{ }; // w h samples quality of a mask that failed to create: never retried
	std::atomic< bool > g_mask_failed{ false }; // main view mask never made: chams back to the core mat
	long long g_frame         = 0;
	long long g_capture_frame = -1000; // last frame a capture landed
	unsigned long long g_seen_area = 0; // largest depth seen this frame ( mask shrink )
	int g_small_frames = 0;
	int g_skipped      = 0;

	n_fx::target_t g_blur{ }, g_shape{ }; // eroded mask or bone capsules
	n_fx::target_t g_preview_shape{ }, g_preview_blur{ }, g_preview_overlay{ };

	template< class T >
	void safe_release( T*& object )
	{
		if ( object ) {
			object->Release( );
			object = nullptr;
		}
	}

	void release_mask( )
	{
		safe_release( g_mask.m_srv );
		safe_release( g_mask.m_resolved );
		safe_release( g_mask.m_rtv );
		safe_release( g_mask.m_texture );
		g_mask = { };
	}

	D3D11_TEXTURE2D_DESC view_texture( ID3D11View* view )
	{
		D3D11_TEXTURE2D_DESC desc{ };
		ID3D11Resource* resource = nullptr;
		if ( view )
			view->GetResource( &resource );
		if ( !resource )
			return desc;
		D3D11_RESOURCE_DIMENSION dimension{ };
		resource->GetType( &dimension );
		if ( dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D )
			static_cast< ID3D11Texture2D* >( resource )->GetDesc( &desc );
		resource->Release( );
		return desc;
	}

	/* scene pass = colour target bound, same size as the depth. shadow depth passes ( no rtv, square atlas ) also draw the marker mesh:
	   captured there the mask is the shadow map and the glow lands as a speck */
	bool scene_pass( ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv )
	{
		if ( !rtv )
			return false;
		if ( !dsv )
			return true;
		const D3D11_TEXTURE2D_DESC color = view_texture( rtv ), depth = view_texture( dsv );
		return color.Width && color.Width == depth.Width && color.Height == depth.Height;
	}

	/* g_mask_lock held. target the redraw goes to: nullptr = this depth is not the main view ( a smaller one: reflections, panels ) */
	ID3D11RenderTargetView* ensure_mask( ID3D11DeviceContext* context, ID3D11DepthStencilView* dsv, ID3D11RenderTargetView* rtv )
	{
		if ( !scene_pass( rtv, dsv ) )
			return nullptr;
		if ( dsv ) {
			D3D11_DEPTH_STENCIL_VIEW_DESC view{ };
			dsv->GetDesc( &view );
			if ( view.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D && view.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2DMS )
				return nullptr;
		}
		const D3D11_TEXTURE2D_DESC desc = view_texture( dsv ? static_cast< ID3D11View* >( dsv ) : rtv );
		if ( !desc.Width || !desc.Height || desc.ArraySize != 1 )
			return nullptr;

		const unsigned long long area = static_cast< unsigned long long >( desc.Width ) * desc.Height;
		g_seen_area                   = std::max( g_seen_area, area );

		if ( g_mask.m_texture && g_mask.m_width == desc.Width && g_mask.m_height == desc.Height && g_mask.m_samples == desc.SampleDesc.Count &&
		     g_mask.m_quality == desc.SampleDesc.Quality )
			return g_mask.m_rtv;

		// same area, other sample count = msaa toggled: rebuilt
		if ( g_mask.m_texture && area < static_cast< unsigned long long >( g_mask.m_width ) * g_mask.m_height ) {
			++g_skipped;
			return nullptr;
		}

		const UINT key[ 4 ] = { desc.Width, desc.Height, desc.SampleDesc.Count, desc.SampleDesc.Quality };
		if ( !std::memcmp( key, g_failed_desc, sizeof( key ) ) )
			return nullptr;

		release_mask( );

		D3D11_TEXTURE2D_DESC mask{ };
		mask.Width      = desc.Width;
		mask.Height     = desc.Height;
		mask.MipLevels  = 1;
		mask.ArraySize  = 1;
		mask.Format     = DXGI_FORMAT_R8G8B8A8_UNORM;
		mask.SampleDesc = desc.SampleDesc;
		mask.Usage      = D3D11_USAGE_DEFAULT;
		mask.BindFlags  = D3D11_BIND_RENDER_TARGET | ( desc.SampleDesc.Count == 1 ? D3D11_BIND_SHADER_RESOURCE : 0u );

		bool ok = SUCCEEDED( g_device->CreateTexture2D( &mask, nullptr, &g_mask.m_texture ) ) &&
		          SUCCEEDED( g_device->CreateRenderTargetView( g_mask.m_texture, nullptr, &g_mask.m_rtv ) );
		if ( ok && desc.SampleDesc.Count > 1 ) {
			D3D11_TEXTURE2D_DESC resolved = mask;
			resolved.SampleDesc           = { 1, 0 };
			resolved.BindFlags            = D3D11_BIND_SHADER_RESOURCE;
			ok                            = SUCCEEDED( g_device->CreateTexture2D( &resolved, nullptr, &g_mask.m_resolved ) );
		}
		else if ( ok ) {
			g_mask.m_resolved = g_mask.m_texture;
			g_mask.m_resolved->AddRef( );
		}
		ok = ok && SUCCEEDED( g_device->CreateShaderResourceView( g_mask.m_resolved, nullptr, &g_mask.m_srv ) );

		MESSAGE_INFO( "[esp] inner glow: mask %ux%u x%u q%u %s", desc.Width, desc.Height, desc.SampleDesc.Count, desc.SampleDesc.Quality,
		              ok ? "created" : "CREATE FAILED" );
		if ( !ok ) {
			release_mask( );
			std::memcpy( g_failed_desc, key, sizeof( key ) );
			g_mask_failed.store( true );
			return nullptr;
		}

		g_mask.m_width   = desc.Width;
		g_mask.m_height  = desc.Height;
		g_mask.m_samples = desc.SampleDesc.Count;
		g_mask.m_quality = desc.SampleDesc.Quality;

		const float zero[ 4 ]{ };
		context->ClearRenderTargetView( g_mask.m_rtv, zero );
		return g_mask.m_rtv;
	}

	void learn( const int k, ID3D11ShaderResourceView* srv, const UINT slot, ID3D11DeviceContext* context )
	{
		ID3D11PixelShader* shader = nullptr;
		context->PSGetShader( &shader, nullptr, nullptr );
		std::lock_guard lock( g_mask_lock );
		if ( !shader || g_mark[ k ].m_srv.load( ) || !g_active.load( ) ) {
			safe_release( shader );
			return;
		}
		srv->AddRef( );
		g_mark[ k ].m_slot.store( slot );
		g_mark[ k ].m_ps.store( shader ); // keeps the PSGetShader ref
		g_mark[ k ].m_srv.store( srv, std::memory_order_release );
		g_mark[ k ].m_failed.store( false );
		MESSAGE_INFO( "[esp] inner glow: %s marker found, ps slot %u ( view %p shader %p )", k ? "occluded" : "visible", slot, static_cast< void* >( srv ),
		              static_cast< void* >( shader ) );
	}

	void forget( mark_t& mark )
	{
		if ( ID3D11ShaderResourceView* const srv = mark.m_srv.exchange( nullptr ) )
			srv->Release( );
		if ( ID3D11PixelShader* const shader = mark.m_ps.exchange( nullptr ) )
			shader->Release( );
	}

	/* learning: our marker = a 1 mip 32x2 ( visible ) / 2x32 ( occluded ) texture, nothing else in cs2 has those */
	int scan( ID3D11DeviceContext* context )
	{
		// learn from the scene pass only: a shadow pass shader never matches the scene draw after
		{
			ID3D11RenderTargetView* rtv = nullptr;
			ID3D11DepthStencilView* dsv = nullptr;
			context->OMGetRenderTargets( 1, &rtv, &dsv );
			const bool scene = scene_pass( rtv, dsv );
			safe_release( rtv );
			safe_release( dsv );
			if ( !scene )
				return -1;
		}

		constexpr UINT k_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
		ID3D11ShaderResourceView* views[ k_slots ]{ };
		context->PSGetShaderResources( 0, k_slots, views );

		int found = -1;
		for ( UINT slot = 0; slot < k_slots; ++slot ) {
			ID3D11ShaderResourceView* const view = views[ slot ];
			if ( !view )
				continue;
			if ( found < 0 ) {
				D3D11_SHADER_RESOURCE_VIEW_DESC desc{ };
				view->GetDesc( &desc );
				// vtex BGRA8888: an 8 bit rgba / bgra view. skips the block compressed bulk before the resource ref
				const bool rgba8 = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
				                   desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
				if ( rgba8 && desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ) {
					ID3D11Resource* resource = nullptr;
					view->GetResource( &resource );
					if ( resource ) {
						D3D11_RESOURCE_DIMENSION dimension{ };
						resource->GetType( &dimension );
						if ( dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D ) {
							D3D11_TEXTURE2D_DESC texture{ };
							static_cast< ID3D11Texture2D* >( resource )->GetDesc( &texture );
							const int k = texture.MipLevels != 1 || texture.ArraySize != 1 ? -1
							              : texture.Width == 32 && texture.Height == 2  ? 0
							              : texture.Width == 2 && texture.Height == 32  ? 1
							                                                             : -1;
							if ( k >= 0 && !g_mark[ k ].m_srv.load( ) ) {
								learn( k, view, slot, context );
								found = k;
							}
						}
						resource->Release( );
					}
				}
			}
			view->Release( );
		}
		return found;
	}

	int identify( ID3D11DeviceContext* context )
	{
		ID3D11ShaderResourceView* const want[ 2 ] = { g_mark[ 0 ].m_srv.load( std::memory_order_acquire ), g_mark[ 1 ].m_srv.load( std::memory_order_acquire ) };
		ID3D11PixelShader* const shaders[ 2 ] = { g_mark[ 0 ].m_ps.load( std::memory_order_relaxed ), g_mark[ 1 ].m_ps.load( std::memory_order_relaxed ) };
		const UINT slot[ 2 ] = { g_mark[ 0 ].m_slot.load( std::memory_order_relaxed ), g_mark[ 1 ].m_slot.load( std::memory_order_relaxed ) };

		int found = -1;
		if ( want[ 0 ] || want[ 1 ] ) {
			ID3D11PixelShader* shader = nullptr;
			context->PSGetShader( &shader, nullptr, nullptr );
			for ( int k = 0; shader && k < 2 && found < 0; ++k ) {
				if ( !want[ k ] || shader != shaders[ k ] )
					continue;
				ID3D11ShaderResourceView* bound = nullptr;
				context->PSGetShaderResources( slot[ k ], 1, &bound );
				if ( bound ) {
					found = bound == want[ k ] ? k : -1;
					bound->Release( );
				}
			}
			safe_release( shader );
		}
		if ( found < 0 && g_scan.load( std::memory_order_relaxed ) )
			found = scan( context );
		return found;
	}

	/* the game's draw just ran: same draw again into the mask, its depth test kept ( visible = z tested, occluded = xqz ) */
	template< class F >
	void capture( ID3D11DeviceContext* context, F&& redraw )
	{
		const int k = identify( context );
		if ( k < 0 )
			return;

		std::lock_guard lock( g_mask_lock );
		if ( !g_active.load( ) || !g_mark_ps )
			return;

		ID3D11RenderTargetView* rtvs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{ };
		ID3D11DepthStencilView* dsv = nullptr;
		context->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv );

		if ( ID3D11RenderTargetView* const target = ensure_mask( context, dsv, rtvs[ 0 ] ) ) {
			ID3D11BlendState* blend = nullptr;
			float factor[ 4 ]{ };
			UINT sample_mask = 0;
			ID3D11PixelShader* shader = nullptr;
			context->OMGetBlendState( &blend, factor, &sample_mask );
			context->PSGetShader( &shader, nullptr, nullptr );

			UINT viewports = 1;
			context->RSGetViewports( &viewports, &g_mask.m_viewport );
			if ( !viewports )
				g_mask.m_viewport = { 0.f, 0.f, static_cast< float >( g_mask.m_width ), static_cast< float >( g_mask.m_height ), 0.f, 1.f };

			context->OMSetRenderTargets( 1, &target, dsv );
			context->OMSetBlendState( g_mark_blend[ k ], nullptr, 0xffffffff );
			context->PSSetShader( g_mark_ps, nullptr, 0 );
			redraw( );
			// back with the game's own count: trailing null slots would overlap om uavs bound after its rtvs
			UINT bound = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
			while ( bound && !rtvs[ bound - 1 ] )
				--bound;
			context->OMSetRenderTargets( bound, bound ? rtvs : nullptr, dsv );
			context->OMSetBlendState( blend, factor, sample_mask );
			context->PSSetShader( shader, nullptr, 0 );

			safe_release( blend );
			safe_release( shader );
			g_capture_frame = g_frame;
			g_mark[ k ].m_hits.fetch_add( 1, std::memory_order_relaxed );
		}

		for ( auto& rtv : rtvs )
			safe_release( rtv );
		safe_release( dsv );
	}

	ID3DBlob* compile( const char* source, const char* profile )
	{
		const n_fx::compile_fn fn = n_fx::compiler( );
		ID3DBlob* code            = nullptr;
		ID3DBlob* errors          = nullptr;
		if ( !fn || FAILED( fn( source, std::strlen( source ), "inner_glow", nullptr, nullptr, "main", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) ) {
			if ( errors )
				MESSAGE_INFO( "[esp] inner glow: %s compile: %s", profile, static_cast< const char* >( errors->GetBufferPointer( ) ) );
			safe_release( code );
		}
		safe_release( errors );
		return code;
	}

	bool create_objects( )
	{
		ID3DBlob* const mark = compile( k_mark_ps, "ps_5_0" );
		ID3DBlob* const vs   = compile( k_capsule_vs, "vs_5_0" );
		bool ok              = mark && vs && SUCCEEDED( g_device->CreatePixelShader( mark->GetBufferPointer( ), mark->GetBufferSize( ), nullptr, &g_mark_ps ) ) &&
		          SUCCEEDED( g_device->CreateVertexShader( vs->GetBufferPointer( ), vs->GetBufferSize( ), nullptr, &g_capsule_vs ) );

		if ( ok ) {
			const D3D11_INPUT_ELEMENT_DESC layout[] = {
				{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};
			ok = SUCCEEDED( g_device->CreateInputLayout( layout, 3, vs->GetBufferPointer( ), vs->GetBufferSize( ), &g_capsule_layout ) );
		}
		if ( mark )
			mark->Release( );
		if ( vs )
			vs->Release( );

		D3D11_BLEND_DESC blend{ };
		auto& b      = blend.RenderTarget[ 0 ];
		b.SrcBlend = b.SrcBlendAlpha = D3D11_BLEND_ONE;
		b.DestBlend = b.DestBlendAlpha = D3D11_BLEND_ZERO;
		b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		for ( int k = 0; ok && k < 2; ++k ) {
			blend.RenderTarget[ 0 ].RenderTargetWriteMask = static_cast< UINT8 >( k ? D3D11_COLOR_WRITE_ENABLE_GREEN : D3D11_COLOR_WRITE_ENABLE_RED );
			ok                                            = SUCCEEDED( g_device->CreateBlendState( &blend, &g_mark_blend[ k ] ) );
		}

		D3D11_BLEND_DESC max{ };
		auto& m                 = max.RenderTarget[ 0 ];
		m.BlendEnable           = TRUE;
		m.SrcBlend = m.DestBlend = m.SrcBlendAlpha = m.DestBlendAlpha = D3D11_BLEND_ONE;
		m.BlendOp = m.BlendOpAlpha = D3D11_BLEND_OP_MAX;
		m.RenderTargetWriteMask    = D3D11_COLOR_WRITE_ENABLE_ALL;

		D3D11_RASTERIZER_DESC raster{ };
		raster.FillMode = D3D11_FILL_SOLID;
		raster.CullMode = D3D11_CULL_NONE;

		D3D11_DEPTH_STENCIL_DESC depth{ };

		D3D11_SAMPLER_DESC sampler{ };
		sampler.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampler.MaxLOD   = D3D11_FLOAT32_MAX;

		return ok && SUCCEEDED( g_device->CreateBlendState( &max, &g_max_blend ) ) && SUCCEEDED( g_device->CreateRasterizerState( &raster, &g_raster ) ) &&
		       SUCCEEDED( g_device->CreateDepthStencilState( &depth, &g_no_depth ) ) && SUCCEEDED( g_device->CreateSamplerState( &sampler, &g_linear ) );
	}

	void release_objects( )
	{
		safe_release( g_mark_ps );
		for ( auto& blend : g_mark_blend )
			safe_release( blend );
		safe_release( g_capsule_vs );
		safe_release( g_capsule_layout );
		safe_release( g_max_blend );
		safe_release( g_raster );
		safe_release( g_no_depth );
		safe_release( g_linear );
		safe_release( g_capsule_vb );
		g_capsule_vb_size = 0;
	}

	/* render thread, device known. the draw hook is shared with weapon sheen ( screen/draw_hook.cpp ) */
	bool install( )
	{
		g_device = n_fx::device( );
		if ( !g_device || !create_objects( ) ) {
			MESSAGE_INFO( "[esp] inner glow: d3d11 objects failed, chams core look stays" );
			release_objects( );
			return false;
		}
		return n_draw_hook::install( );
	}

	/* per frame: scan only for a class with targets and no view yet. 240 scanned frames without it = marker broken ( vtex / material /
	   view format ): m_failed, chams back to the core mat for that class. a learned view unseen for 1800 frames with targets up = the
	   texture got a new view: learn again */
	void update_scan( const settings_t& s )
	{
		bool scan = false;
		for ( int k = 0; k < 2; ++k ) {
			mark_t& mark    = g_mark[ k ];
			const int hits  = mark.m_hits.exchange( 0 );
			const bool want = s.m_targets[ k ] > 0;
			if ( mark.m_srv.load( ) ) {
				mark.m_scan_frames = 0;
				mark.m_idle_frames = hits || !want ? 0 : mark.m_idle_frames + 1;
				if ( mark.m_idle_frames >= 1800 ) {
					std::lock_guard lock( g_mask_lock );
					forget( mark );
					mark.m_idle_frames = 0;
					MESSAGE_INFO( "[esp] inner glow: %s marker unseen 1800 frames, learning again", k ? "occluded" : "visible" );
				}
				continue;
			}
			if ( !want || mark.m_failed.load( ) )
				continue;
			if ( ++mark.m_scan_frames >= 240 ) {
				mark.m_failed.store( true );
				MESSAGE_INFO( "[esp] inner glow: %s marker not seen in 240 frames of draws ( vtex load / material / view format? ), core mat fallback",
				              k ? "occluded" : "visible" );
				continue;
			}
			scan = true;
		}
		g_scan.store( scan );
	}

	void rgba( float ( &out )[ 4 ], const c_color& color )
	{
		for ( int i = 0; i < 4; ++i )
			out[ i ] = static_cast< float >( color[ i ] ) / 255.f;
	}

	/* bones mode: ndc capsules -> mask px quads ( csgo after_glow capsule vertices ), MAX into g_shape */
	bool draw_capsules( ID3D11DeviceContext* context, const settings_t& s, ID3D11PixelShader* shader )
	{
		struct vertex_t {
			float m_p[ 2 ], m_s[ 4 ], m_r[ 4 ];
		};

		const D3D11_VIEWPORT& vp = g_mask.m_viewport;
		const float half_w = 0.5f * vp.Width, half_h = 0.5f * vp.Height;
		const float inv_w = 1.f / static_cast< float >( g_mask.m_width ), inv_h = 1.f / static_cast< float >( g_mask.m_height );
		const float left_bound = vp.TopLeftX, top_bound = vp.TopLeftY, right_bound = vp.TopLeftX + vp.Width, bottom_bound = vp.TopLeftY + vp.Height;

		std::vector< vertex_t > vertices;
		vertices.reserve( s.m_capsules.size( ) * 6 );
		for ( const projected_t& c : s.m_capsules ) {
			const float ax = left_bound + ( c.m_a[ 0 ] + 1.f ) * half_w, ay = top_bound + ( 1.f - c.m_a[ 1 ] ) * half_h;
			const float bx = left_bound + ( c.m_b[ 0 ] + 1.f ) * half_w, by = top_bound + ( 1.f - c.m_b[ 1 ] ) * half_h;
			// sigma floored so far players don't shimmer
			const float sa = std::max( c.m_sigma[ 0 ] * half_h, 0.75f ), sb = std::max( c.m_sigma[ 1 ] * half_h, 0.75f );
			const float reach = 3.f * std::max( sa, sb );
			const float left = std::max( std::min( ax, bx ) - reach, left_bound ), right = std::min( std::max( ax, bx ) + reach, right_bound );
			const float top = std::max( std::min( ay, by ) - reach, top_bound ), bottom = std::min( std::max( ay, by ) + reach, bottom_bound );
			if ( left >= right || top >= bottom )
				continue;
			const auto corner = [ & ]( const float x, const float y ) { return vertex_t{ { x, y }, { ax, ay, bx, by }, { sa, sb, inv_w, inv_h } }; };
			for ( const vertex_t& v : { corner( left, top ), corner( right, top ), corner( left, bottom ), corner( right, top ), corner( right, bottom ), corner( left, bottom ) } )
				vertices.push_back( v );
		}

		const float zero[ 4 ]{ };
		context->ClearRenderTargetView( g_shape.m_rtv, zero );
		if ( vertices.empty( ) )
			return true;

		const UINT bytes = static_cast< UINT >( vertices.size( ) * sizeof( vertex_t ) );
		if ( bytes > g_capsule_vb_size ) {
			safe_release( g_capsule_vb );
			D3D11_BUFFER_DESC desc{ };
			desc.ByteWidth      = std::max( bytes, 64u * 6u * static_cast< UINT >( sizeof( vertex_t ) ) ) * 2u;
			desc.Usage          = D3D11_USAGE_DYNAMIC;
			desc.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if ( FAILED( g_device->CreateBuffer( &desc, nullptr, &g_capsule_vb ) ) ) {
				g_capsule_vb_size = 0;
				return false;
			}
			g_capsule_vb_size = desc.ByteWidth;
		}

		D3D11_MAPPED_SUBRESOURCE mapped{ };
		if ( FAILED( context->Map( g_capsule_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			return false;
		std::memcpy( mapped.pData, vertices.data( ), bytes );
		context->Unmap( g_capsule_vb, 0 );

		const UINT stride = sizeof( vertex_t ), offset = 0;
		const D3D11_VIEWPORT full{ 0.f, 0.f, static_cast< float >( g_mask.m_width ), static_cast< float >( g_mask.m_height ), 0.f, 1.f };
		ID3D11ShaderResourceView* const none = nullptr;

		context->IASetInputLayout( g_capsule_layout );
		context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		context->IASetVertexBuffers( 0, 1, &g_capsule_vb, &stride, &offset );
		context->VSSetShader( g_capsule_vs, nullptr, 0 );
		context->GSSetShader( nullptr, nullptr, 0 );
		context->HSSetShader( nullptr, nullptr, 0 );
		context->DSSetShader( nullptr, nullptr, 0 );
		context->PSSetShader( shader, nullptr, 0 );
		context->PSSetShaderResources( 0, 1, &g_mask.m_srv );
		context->PSSetSamplers( 0, 1, &g_linear );
		context->RSSetState( g_raster );
		context->RSSetViewports( 1, &full );
		context->OMSetDepthStencilState( g_no_depth, 0 );
		context->OMSetBlendState( g_max_blend, nullptr, 0xffffffff );
		context->OMSetRenderTargets( 1, &g_shape.m_rtv, nullptr );
		context->Draw( static_cast< UINT >( vertices.size( ) ), 0 );
		context->PSSetShaderResources( 0, 1, &none );
		context->OMSetRenderTargets( 0, nullptr, nullptr );
		return true;
	}

	/* g_mask_lock held, mask captured this frame or the last */
	void composite( n_fx::frame_t& frame, const settings_t& s )
	{
		ID3D11PixelShader* const blur    = n_fx::pixel_shader( k_blur_shader );
		ID3D11PixelShader* const inner   = n_fx::pixel_shader( k_inner_shader );
		ID3D11PixelShader* const capsule = n_fx::pixel_shader( k_capsule_shader );
		ID3D11PixelShader* const bone    = n_fx::pixel_shader( k_bone_shader );
		if ( !g_mask.m_srv || !frame.m_height )
			return;

		ID3D11DeviceContext* const context = frame.m_context;
		if ( g_mask.m_samples > 1 )
			context->ResolveSubresource( g_mask.m_resolved, 0, g_mask.m_texture, 0, DXGI_FORMAT_R8G8B8A8_UNORM );

		const D3D11_VIEWPORT& vp = g_mask.m_viewport;
		const float mw = static_cast< float >( g_mask.m_width ), mh = static_cast< float >( g_mask.m_height );

		/* c0 = mask texel, c1 = back buffer uv -> mask uv, c7 = ( intensity, -, reach px, silhouette mode ), c10 / c11 = class colours.
		   reach in back buffer px ( csgo frame px ): scaled to the scene's res */
		float constants[ 12 ][ 4 ]{ };
		constants[ 0 ][ 0 ] = 1.f / mw;
		constants[ 0 ][ 1 ] = 1.f / mh;
		constants[ 1 ][ 0 ] = vp.TopLeftX / mw;
		constants[ 1 ][ 1 ] = vp.TopLeftY / mh;
		constants[ 1 ][ 2 ] = vp.Width / mw;
		constants[ 1 ][ 3 ] = vp.Height / mh;
		constants[ 7 ][ 0 ] = std::clamp( s.m_intensity, 0.25f, 4.f );
		constants[ 7 ][ 2 ] = std::min( std::clamp( s.m_size, k_min_glow_radius, k_max_glow_radius ) * vp.Height / static_cast< float >( frame.m_height ), 31.f );
		constants[ 7 ][ 3 ] = s.m_model ? 1.f : 0.f;
		std::memcpy( constants[ 10 ], s.m_visible, sizeof( s.m_visible ) );
		std::memcpy( constants[ 11 ], s.m_occluded, sizeof( s.m_occluded ) );

		if ( s.m_bones ) {
			if ( s.m_capsules.empty( ) || !capsule || !bone || !g_shape.ensure( g_device, g_mask.m_width, g_mask.m_height, DXGI_FORMAT_R16G16B16A16_FLOAT ) )
				return;
			if ( draw_capsules( context, s, capsule ) )
				n_fx::draw( bone, frame.m_rtv, frame.m_width, frame.m_height, { g_shape.m_srv }, constants[ 0 ], 12, n_fx::e_blend::add_src_alpha );
			return;
		}

		if ( !blur || !inner || !g_blur.ensure( g_device, g_mask.m_width, g_mask.m_height, DXGI_FORMAT_R16G16B16A16_FLOAT ) )
			return;
		auto* source = g_mask.m_srv;
		if ( s.m_model ) {
			auto* erode = n_fx::pixel_shader( k_erode_shader );
			if ( !erode || !g_shape.ensure( g_device, g_mask.m_width, g_mask.m_height, DXGI_FORMAT_R8G8B8A8_UNORM ) )
				return;
			n_fx::draw( erode, g_shape.m_rtv, g_mask.m_width, g_mask.m_height, { source }, constants[ 0 ], 12 );
			source = g_shape.m_srv;
		}
		n_fx::draw( blur, g_blur.m_rtv, g_mask.m_width, g_mask.m_height, { source }, constants[ 0 ], 12 );
		n_fx::draw( inner, frame.m_rtv, frame.m_width, frame.m_height, { g_blur.m_srv, g_mask.m_srv }, constants[ 0 ], 12, n_fx::e_blend::add_src_alpha );
	}

	bool write_markers( )
	{
		const bool ok = n_inner_glow::write_loose( "materials/botox/ig_mark_vis.vtex_c", n_inner_glow_vtex::k_mark_visible, sizeof( n_inner_glow_vtex::k_mark_visible ) ) &&
		                n_inner_glow::write_loose( "materials/botox/ig_mark_occ.vtex_c", n_inner_glow_vtex::k_mark_occluded, sizeof( n_inner_glow_vtex::k_mark_occluded ) );
		MESSAGE_INFO( "[esp] inner glow: marker vtex_c %s", ok ? "ok" : "WRITE FAILED" );
		return ok;
	}
}

/* game\csgo\bin\win64\client.dll -> game\csgo ( loose files load like precip's vpcf_c ). same bytes on disk = left alone */
bool n_inner_glow::write_loose( const char* name, const unsigned char* data, const std::size_t size )
{
	char path[ MAX_PATH ]{ };
	const HMODULE client = GetModuleHandleA( "client.dll" );
	if ( !client || !GetModuleFileNameA( client, path, MAX_PATH ) )
		return false;
	std::error_code error;
	const std::filesystem::path target = std::filesystem::path( path ).parent_path( ).parent_path( ).parent_path( ) / name;
	std::filesystem::create_directories( target.parent_path( ), error );
	if ( std::filesystem::file_size( target, error ) == size && !error ) {
		std::ifstream in( target, std::ios::binary );
		std::vector< char > disk( size );
		if ( in.read( disk.data( ), static_cast< std::streamsize >( size ) ) && !std::memcmp( disk.data( ), data, size ) )
			return true;
	}
	std::ofstream out( target, std::ios::binary | std::ios::trunc );
	out.write( reinterpret_cast< const char* >( data ), static_cast< std::streamsize >( size ) );
	out.close( );
	return out.good( );
}

void n_inner_glow::after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
{
	if ( g_active.load( std::memory_order_relaxed ) )
		capture( context, redraw );
}

void n_inner_glow::publish( const std::vector< capsule_t >& capsules, const int visible, const int occluded )
{
	settings_t s{ };
	s.m_on          = GET_VARIABLE( g_variables.m_inner_glow, bool ) && ( visible > 0 || occluded > 0 );
	s.m_model       = GET_VARIABLE( g_variables.m_inner_glow_model, bool );
	s.m_bones       = !s.m_model && GET_VARIABLE( g_variables.m_inner_glow_bones, bool );
	s.m_size        = GET_VARIABLE( g_variables.m_inner_glow_size, float );
	s.m_intensity   = GET_VARIABLE( g_variables.m_inner_glow_intensity, float );
	s.m_targets[ 0 ] = visible;
	s.m_targets[ 1 ] = occluded;
	rgba( s.m_visible, GET_VARIABLE( g_variables.m_inner_glow_vis_color, c_color ) );
	rgba( s.m_occluded, GET_VARIABLE( g_variables.m_inner_glow_invis_color, c_color ) );

	/* csgo run( ): w < 1 = behind / at the camera, capsule dropped. sigma = radius x width x focal / w ( focal = clip y per unit ) */
	const float( *m )[ 4 ][ 4 ] = s.m_on && s.m_bones ? Math::ViewMatrix( ) : nullptr;
	if ( m ) {
		const auto& v       = *m;
		const float focal   = std::sqrt( v[ 1 ][ 0 ] * v[ 1 ][ 0 ] + v[ 1 ][ 1 ] * v[ 1 ][ 1 ] + v[ 1 ][ 2 ] * v[ 1 ][ 2 ] );
		const float width   = std::clamp( GET_VARIABLE( g_variables.m_inner_glow_bone_width, float ), 10.f, 150.f ) / 100.f;
		const auto project = [ & ]( const Vector3D& p, float( &ndc )[ 2 ], float& w ) {
			w = v[ 3 ][ 0 ] * p.x + v[ 3 ][ 1 ] * p.y + v[ 3 ][ 2 ] * p.z + v[ 3 ][ 3 ];
			if ( !( w >= 1.f ) )
				return false;
			ndc[ 0 ] = ( v[ 0 ][ 0 ] * p.x + v[ 0 ][ 1 ] * p.y + v[ 0 ][ 2 ] * p.z + v[ 0 ][ 3 ] ) / w;
			ndc[ 1 ] = ( v[ 1 ][ 0 ] * p.x + v[ 1 ][ 1 ] * p.y + v[ 1 ][ 2 ] * p.z + v[ 1 ][ 3 ] ) / w;
			return std::isfinite( ndc[ 0 ] ) && std::isfinite( ndc[ 1 ] );
		};
		s.m_capsules.reserve( capsules.size( ) );
		for ( const capsule_t& c : capsules ) {
			projected_t p{ };
			float wa = 0.f, wb = 0.f;
			if ( c.radius <= 0.f || !project( c.a, p.m_a, wa ) || !project( c.b, p.m_b, wb ) )
				continue;
			p.m_sigma[ 0 ] = c.radius * width * focal / wa;
			p.m_sigma[ 1 ] = c.radius * width * focal / wb;
			s.m_capsules.push_back( p );
		}
	}

	std::lock_guard lock( g_settings_lock );
	g_settings = std::move( s );
}

void n_inner_glow::run( n_fx::frame_t& frame )
{
	settings_t s{ };
	{
		std::lock_guard lock( g_settings_lock );
		s = g_settings;
	}

	if ( s.m_on && !g_install.load( ) )
		g_install.store( install( ) ? 1 : -1 );

	const bool on = s.m_on && g_install.load( ) > 0;
	g_active.store( on );
	update_scan( on ? s : settings_t{ } );

	std::lock_guard lock( g_mask_lock );
	if ( on && g_mask.m_texture && g_frame - g_capture_frame <= 1 )
		composite( frame, s );

	/* every frame, not on a record time flag: deferred lists of frame N + 1 may be recorded before this Present */
	if ( g_mask.m_rtv ) {
		const float zero[ 4 ]{ };
		frame.m_context->ClearRenderTargetView( g_mask.m_rtv, zero );
	}

	/* the main view got smaller ( res change ): every depth seen is under the mask for 120 frames = drop it, the next capture remakes it */
	const unsigned long long area = static_cast< unsigned long long >( g_mask.m_width ) * g_mask.m_height;
	g_small_frames                = g_mask.m_texture && g_seen_area && g_seen_area < area ? g_small_frames + 1 : 0;
	if ( g_small_frames >= 120 ) {
		MESSAGE_INFO( "[esp] inner glow: scene depth now smaller than the mask, remaking" );
		release_mask( );
		g_small_frames = 0;
	}
	g_seen_area = 0;

	static long long s_last_log = 0;
	if ( on && g_frame - s_last_log >= 600 ) {
		s_last_log = g_frame;
		MESSAGE_INFO( "[esp] inner glow: frame %lld targets %d / %d markers %s / %s, last capture %lld frames ago, skipped %d small views, %s mode %zu capsules",
		              g_frame, s.m_targets[ 0 ], s.m_targets[ 1 ], g_mark[ 0 ].m_srv.load( ) ? "found" : "not found",
		              g_mark[ 1 ].m_srv.load( ) ? "found" : "not found", g_frame - g_capture_frame, g_skipped, s.m_model ? "silhouette" : ( s.m_bones ? "bones" : "box" ),
		              s.m_capsules.size( ) );
		g_skipped = 0;
	}
	++g_frame;
}

void n_inner_glow::release( )
{
	g_active.store( false );
	g_scan.store( false );

	n_draw_hook::release( ); // hooks off + detours waited out before the objects they use go

	std::lock_guard lock( g_mask_lock );
	release_mask( );
	for ( auto& mark : g_mark )
		forget( mark );
	g_blur.release( );
	g_shape.release( );
	release_objects( );
}

namespace
{
	/* unload: release_preview runs before the menu's last frames, so nothing may be built again after it */
	std::atomic< bool > g_preview_released{ false };
}

ID3D11ShaderResourceView* n_inner_glow::preview_overlay( ID3D11ShaderResourceView* agent, unsigned int width, unsigned int height, float split )
{
	if ( g_preview_released.load( ) || !agent || !width || !height || !GET_VARIABLE( g_variables.m_inner_glow, bool ) || !GET_VARIABLE( g_variables.m_inner_glow_model, bool ) )
		return nullptr;
	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) )
		return nullptr;
	auto* erode = n_fx::pixel_shader( k_erode_shader );
	auto* blur = n_fx::pixel_shader( k_blur_shader );
	auto* inner = n_fx::pixel_shader( k_inner_shader );
	auto* device = n_fx::device( );
	if ( !erode || !blur || !inner || !g_preview_shape.ensure( device, width, height, DXGI_FORMAT_R8G8B8A8_UNORM ) ||
	     !g_preview_blur.ensure( device, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT ) || !g_preview_overlay.ensure( device, width, height, DXGI_FORMAT_R8G8B8A8_UNORM ) )
		return nullptr;

	float constants[ 12 ][ 4 ]{ };
	constants[ 0 ][ 0 ] = 1.f / static_cast< float >( width );
	constants[ 0 ][ 1 ] = 1.f / static_cast< float >( height );
	constants[ 1 ][ 2 ] = constants[ 1 ][ 3 ] = 1.f;
	constants[ 6 ][ 0 ] = 1.f; // preview uses layer alpha and split tint
	constants[ 6 ][ 1 ] = split;
	constants[ 7 ][ 0 ] = std::clamp( GET_VARIABLE( g_variables.m_inner_glow_intensity, float ), 0.25f, 4.f );
	constants[ 7 ][ 2 ] = std::clamp( GET_VARIABLE( g_variables.m_inner_glow_size, float ), k_min_glow_radius, k_max_glow_radius );
	constants[ 7 ][ 3 ] = 1.f;
	rgba( constants[ 10 ], GET_VARIABLE( g_variables.m_inner_glow_vis_color, c_color ) );
	rgba( constants[ 11 ], GET_VARIABLE( g_variables.m_inner_glow_invis_color, c_color ) );

	const n_fx::state_guard_t guard( n_fx::context( ) );
	n_fx::draw( erode, g_preview_shape.m_rtv, width, height, { agent }, constants[ 0 ], 12 );
	n_fx::draw( blur, g_preview_blur.m_rtv, width, height, { g_preview_shape.m_srv }, constants[ 0 ], 12 );
	n_fx::draw( inner, g_preview_overlay.m_rtv, width, height, { g_preview_blur.m_srv }, constants[ 0 ], 12 );
	return g_preview_overlay.m_srv;
}

void n_inner_glow::release_preview( )
{
	std::lock_guard lock( n_fx::g_lock );
	g_preview_released.store( true );
	g_preview_overlay.release( );
	g_preview_blur.release( );
	g_preview_shape.release( );
}

bool n_inner_glow::marker_ok( const bool occluded )
{
	return g_install.load( std::memory_order_relaxed ) > 0 && !g_mask_failed.load( std::memory_order_relaxed ) &&
	       !g_mark[ occluded ? 1 : 0 ].m_failed.load( std::memory_order_relaxed );
}

const char* n_inner_glow::marker_texture( const bool occluded )
{
	static const bool written = write_markers( );
	return written ? k_mark_path[ occluded ? 1 : 0 ] : nullptr;
}
