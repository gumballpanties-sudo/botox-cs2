#define NOMINMAX
#include "sheen_draw.h"
#include "../esp/inner_glow.h"
#include "../esp/inner_glow_vtex.h"
#include "../screen/draw_hook.h"
#include "../oldhuds/oldhuds.h"
#include "../screen/fx.h"
#include "../../utils/utils.h"
#include "../../menu/menu_deps.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
	/* csgo_effects vs ( shaders_pc_dir.vpk, all 24 combos, RE 12-08 ): inputs v0..v5 below in this order, then optional SV_VertexID /
	   COLOR1 / TEXCOORD3. NORMAL0 = float3, or in odd combos one packed uint ( octahedral, bits 12..21 / 22..31 ): read as uint3 here
	   ( d3d11: layout format vs shader type = plain reinterpret ), a float normal always has y or z bits or x = +-1. instance =
	   g_instanceBuffer[ TEXCOORD13 ] ( t13 ), transform = g_transformBuffer ( t12 ) at nTransformIndex, or + BLENDINDICES.x + 2 when blend
	   count ( flags bits 16..19 ) is 1. position scaled by g_vCodeDrivenScale ( cb0[ 11 ] ) and, skinned, by transform[ nTransformIndex ][ 0 ][ 2 ].
	   clip_pos repeats the game's op order exactly: same depth as the game's sheen draw. g1[ 18 ].w = g_flGameTime, g1[ 24 ] =
	   g_vWorldToCameraOffset, g1[ 26 ] = g_vCameraPositionWs.
	   ps = tf2 weapon_sheen_pass_ps2x.fxc: flat vertex normal reflection into $sheenmap ( cubemap_sheen001, hdr: ENV_MAP_SCALE 1 ) x
	   $sheenmaptint x 10, times the animatedsheen0 frame at the model space uv ( CProxyAnimatedWeaponSheen::InitParams axes: longest bounds
	   axis -> u, its pair -> 1 - v ), alpha = brightest env channel x mask. frame = 25 fps, frame 0 = pass off. normal = botox-tf2
	   fx_sheen_ps.hlsl: saturate( env ) under mask x opacity. k0 = ( period, frames ), k1 = ( env strength, normal, opacity ), k2 = tint */
	constexpr char k_shader[] = R"(
struct vs_in_t{float3 p:POSITION0;float2 uv:TEXCOORD0;uint3 n:NORMAL0;uint4 bi:BLENDINDICES0;uint inst:TEXCOORD13;float4 col:COLOR0;};
struct xf_t{row_major float3x4 m;};
struct inst_t{uint srgb;uint xf;uint pxf;uint vc;uint pvc;uint flags;uint ssd;float fade;};
StructuredBuffer<xf_t> g_xf:register(t12);
StructuredBuffer<inst_t> g_inst:register(t13);
Texture2D<float4> g_bounds:register(t20);
TextureCube<float4> g_env:register(t0);
Texture2DArray<float4> g_mask:register(t1);
SamplerState g_env_s:register(s0);
SamplerState g_mask_s:register(s1);
cbuffer cb_mat:register(b0){float4 g0[12];};
cbuffer cb_view:register(b1){float4 g1[27];};
cbuffer cb_sheen:register(b6){float4 k0;float4 k1;float4 k2;};
struct sheen_t{float2 uv:TEXCOORD0;float3 n:TEXCOORD1;float3 view:TEXCOORD2;nointerpolation float2 frame:TEXCOORD3;float4 pos:SV_Position;};
struct bounds_t{float3 q:TEXCOORD0;float4 pos:SV_Position;};
float3 object_pos(vs_in_t i,inst_t d){
float3 s=g0[11].xyz;
float3 p=0<sqrt(dot(s,s))?i.p*s:i.p;
uint n=(d.flags>>16)&15;
return p*(n>0?g_xf[d.xf].m[0][2]:1.0);}
row_major float3x4 bone(vs_in_t i,inst_t d){
uint n=(d.flags>>16)&15;
return g_xf[n==1?d.xf+i.bi.x+2:d.xf].m;}
float4 clip_pos(float3 w){
float4 r=float4(w,1)+g1[24];
float4 c=r.y*g1[1];
c=g1[0]*r.x+c;
c=g1[2]*r.z+c;
return g1[3]*r.w+c;}
float3 object_normal(uint3 n){
float3 f=asfloat(n);
if(n.y!=0||n.z!=0||abs(f.x)==1)return f;
float2 e=float2((n.x>>12)&1023,n.x>>22)/1023*2-1;
float z=1-abs(e.x)-abs(e.y);
float t=max(-z,0);
e+=e>=0?-t:t;
return normalize(float3(e,z));}
sheen_t vs_sheen(vs_in_t i){
sheen_t o;
inst_t d=g_inst[i.inst];
float3 q=object_pos(i,d);
row_major float3x4 m=bone(i,d);
float4 h=float4(q,1);
float3 w=float3(dot(m[0],h),dot(m[1],h),dot(m[2],h));
o.pos=clip_pos(w);
float3 n=object_normal(i.n);
o.n=float3(dot(m[0].xyz,n),dot(m[1].xyz,n),dot(m[2].xyz,n));
o.view=w-g1[26].xyz;
float3 mx=g_bounds.Load(int3(0,0,0)).xyz;
float3 mn=-g_bounds.Load(int3(1,0,0)).xyz;
float3 e=mx-mn;
float3 a=float3(1,0,0),b=float3(0,0,1);
if(e.y>dot(e,a)){a=float3(0,1,0);b=float3(1,0,0);}
if(e.z>dot(e,a)){a=float3(0,0,1);b=float3(0,1,0);}
float ea=dot(e,a),eb=dot(e,b);
o.uv=float2(dot(q-mn,a)/max(ea,1e-4),1-dot(q-mn,b)/max(eb,1e-4));
float f=floor(fmod(max(g1[18].w,0),k0.x)*25);
o.frame=float2(f,f>=1&&f<k0.y&&ea>0.5&&ea<4096&&eb>0?1:0);
return o;}
float4 ps_sheen(sheen_t i):SV_Target{
if(i.frame.y<=0)discard;
float3 eye=-normalize(i.view);
float3 n=normalize(i.n);
float3 r=2*n*dot(n,eye)-eye;
float3 env=g_env.Sample(g_env_s,r).rgb*k2.rgb*k1.x;
float4 m=g_mask.Sample(g_mask_s,float3(i.uv,i.frame.x));
float4 o=k1.y>0?float4(saturate(env),saturate(m.r*k1.z)):float4(env*m.rgb,max(max(env.r,env.g),env.b)*m.r);
return o;}
bounds_t bounds(vs_in_t i,float side){
bounds_t o;
o.q=object_pos(i,g_inst[i.inst])*side;
o.pos=float4(-0.5*side,0,0.5,1);
return o;}
bounds_t vs_bounds_hi(vs_in_t i){return bounds(i,1);}
bounds_t vs_bounds_lo(vs_in_t i){return bounds(i,-1);}
float4 ps_bounds(bounds_t i):SV_Target{return float4(i.q,1);}
)";

	/* tf2: animatedsheen0 = 60 frames at 25 fps ( tf_sheen_framerate ), stock envmap x 10 */
	constexpr float k_frames    = 60.f;
	constexpr float k_sweep     = k_frames / 25.f;
	constexpr float k_stock_env = 10.f;

	/* botox-assets sheen/ ( tf2 tf2_textures vpk files ), cached under C:\botox-cs2\sheen */
	constexpr const char* k_asset_names[ 2 ] = { "cubemap_sheen001.hdr.vtf", "animatedsheen0.vtf" };

	constexpr char k_mark_path[ 2 ][ 40 ] = { "materials/botox/sheen_mark_color.vtex", "materials/botox/sheen_mark_mask.vtex" };

	/* ---- game thread -> render thread ---- */
	std::mutex g_settings_lock;
	bool g_on = false;
	float g_constants[ 12 ]{ };
	bool g_dirty = true;

	std::atomic< int > g_generated{ 0 };
	std::atomic< int > g_owner{ -1 }; // last hud weapon generated, run( ) restarts bounds when it differs from the last frame's
	int g_last_owner = -1;
	bool g_was_on    = false;

	/* ---- render side ---- */
	std::atomic< int > g_install{ 0 }; // 0 not tried, 1 in, -1 failed
	std::atomic< bool > g_active{ false };
	std::atomic< bool > g_scan{ false };
	std::atomic< bool > g_failed{ false }; // marker scan budget spent: old mat until sheen goes off and on
	std::atomic< int > g_hits{ 0 };

	/* learned marker views ( own refs ) + their ps slots: [ 0 ] 32x4 g_tColor, [ 1 ] 4x32 g_tMask1, + the blend state of that draw ( own
	   ref ). d3d11 keeps stale views: a later draw whose shader skips both slots still has them, the blend state check drops those */
	std::mutex g_learn_lock;
	std::atomic< ID3D11ShaderResourceView* > g_mark[ 2 ]{ };
	std::atomic< UINT > g_slot[ 2 ]{ };
	std::atomic< ID3D11BlendState* > g_blend{ nullptr };
	unsigned long long g_scan_since = 0; // ms, first frame scanned with sheen prims generated
	int g_idle_frames               = 0;

	ID3D11Device* g_device              = nullptr;
	ID3D11VertexShader* g_vs_sheen      = nullptr;
	ID3D11VertexShader* g_vs_bounds[ 2 ]{ }; // hi = max, lo = -min
	ID3D11PixelShader* g_ps_sheen       = nullptr;
	ID3D11PixelShader* g_ps_bounds      = nullptr;
	ID3D11Buffer* g_cb                  = nullptr;
	ID3D11BlendState* g_max_blend       = nullptr;
	ID3D11RasterizerState* g_raster     = nullptr;
	ID3D11DepthStencilState* g_no_depth = nullptr;
	ID3D11Texture2D* g_bounds           = nullptr; // 2x1: texel 0 = max, 1 = -min ( model space )
	ID3D11RenderTargetView* g_bounds_rtv   = nullptr;
	ID3D11ShaderResourceView* g_bounds_srv = nullptr;
	float g_clear                          = -3.0e38f;
	ID3D11ShaderResourceView* g_tex[ 2 ]{ };   // [ 0 ] sheen cube ( t0 ), [ 1 ] mask frames ( t1 )
	ID3D11SamplerState* g_sampler[ 2 ]{ };     // [ 0 ] cube clamp, [ 1 ] mask wrap ( vtf flags 0 )
	ID3D11BlendState* g_sheen_blend = nullptr; // tf2 pass: src alpha / inv src alpha, no alpha writes

	/* asset fetch ( game thread starts it once ): 0 idle, 1 fetching, 2 files on disk, -1 failed */
	std::atomic< int > g_assets{ 0 };
	std::thread g_fetch{ };

	template< class T >
	void safe_release( T*& object )
	{
		if ( object ) {
			object->Release( );
			object = nullptr;
		}
	}

	ID3DBlob* compile( const char* entry, const char* profile )
	{
		const n_fx::compile_fn fn = n_fx::compiler( );
		ID3DBlob* code            = nullptr;
		ID3DBlob* errors          = nullptr;
		if ( !fn || FAILED( fn( k_shader, sizeof( k_shader ) - 1, "weapon_sheen", nullptr, nullptr, entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors ) ) ) {
			MESSAGE_INFO( "[f_materials] sheen draw: %s compile: %s", entry, errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "no d3dcompiler" );
			safe_release( code );
		}
		safe_release( errors );
		return code;
	}

	bool create_vs( const char* entry, ID3D11VertexShader** out )
	{
		ID3DBlob* code = compile( entry, "vs_5_0" );
		const bool ok  = code && SUCCEEDED( g_device->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, out ) );
		safe_release( code );
		return ok;
	}

	bool create_ps( const char* entry, ID3D11PixelShader** out )
	{
		ID3DBlob* code = compile( entry, "ps_5_0" );
		const bool ok  = code && SUCCEEDED( g_device->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, out ) );
		safe_release( code );
		return ok;
	}

	void release_objects( )
	{
		safe_release( g_vs_sheen );
		for ( auto& vs : g_vs_bounds )
			safe_release( vs );
		safe_release( g_ps_sheen );
		safe_release( g_ps_bounds );
		safe_release( g_cb );
		safe_release( g_max_blend );
		safe_release( g_raster );
		safe_release( g_no_depth );
		safe_release( g_bounds_srv );
		safe_release( g_bounds_rtv );
		safe_release( g_bounds );
		for ( auto& tex : g_tex )
			safe_release( tex );
		for ( auto& sampler : g_sampler )
			safe_release( sampler );
		safe_release( g_sheen_blend );
	}

	std::string asset_path( const int i ) { return std::string( n_oldhuds::k_cache_root ) + "sheen\\" + k_asset_names[ i ]; }

	void fetch( )
	{
		bool ok = true;
		for ( int i = 0; i < 2 && !g_ctx.m_unloading; ++i ) {
			std::error_code error;
			const std::string path = asset_path( i );
			if ( std::filesystem::file_size( path, error ) > 128 && !error )
				continue;
			const bool got = n_oldhuds::download( std::string( n_oldhuds::k_assets_url ) + "sheen/" + k_asset_names[ i ], path );
			MESSAGE_INFO( "[f_materials] sheen draw: download %s %s", k_asset_names[ i ], got ? "ok" : "FAILED" );
			ok = ok && got;
		}
		g_assets.store( ok && !g_ctx.m_unloading ? 2 : -1 );
	}

	/* vtf 7.3+ ( resource list ): high res data = mips smallest first, per mip every frame, per frame every face. envmaps before 7.5
	   carry a 7th sphere map face. out = subresource rows for d3d11 ( mip + slice * mips ), into the file's bytes */
	struct vtf_t {
		UINT m_width = 0, m_height = 0, m_mips = 0, m_frames = 0, m_faces = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
		std::vector< D3D11_SUBRESOURCE_DATA > m_data{ };
	};

	bool parse_vtf( const std::vector< std::uint8_t >& b, vtf_t& out )
	{
		const auto u16 = [ & ]( const std::size_t at ) { std::uint16_t v; std::memcpy( &v, &b[ at ], 2 ); return static_cast< UINT >( v ); };
		const auto u32 = [ & ]( const std::size_t at ) { std::uint32_t v; std::memcpy( &v, &b[ at ], 4 ); return v; };
		if ( b.size( ) < 80 || std::memcmp( b.data( ), "VTF", 4 ) || u32( 4 ) != 7 || u32( 8 ) < 3 )
			return false;
		out.m_width  = u16( 16 );
		out.m_height = u16( 18 );
		const std::uint32_t flags = u32( 20 );
		out.m_frames = u16( 24 );
		const UINT first = u16( 26 );
		const std::uint32_t format = u32( 52 );
		out.m_mips = b[ 56 ];
		const bool envmap = ( flags & 0x4000 ) != 0;
		out.m_faces = envmap ? ( u32( 8 ) < 5 && first != 0xffff ? 7 : 6 ) : 1;
		out.m_format = format == 13 ? DXGI_FORMAT_BC1_UNORM : format == 24 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_UNKNOWN;
		if ( out.m_format == DXGI_FORMAT_UNKNOWN || !out.m_width || !out.m_height || !out.m_mips || !out.m_frames || u16( 63 ) > 1 )
			return false;

		std::size_t high = 0;
		const UINT resources = u32( 68 );
		for ( UINT r = 0; r < resources && 80 + r * 8 + 8 <= b.size( ); ++r )
			if ( b[ 80 + r * 8 ] == 0x30 && !b[ 81 + r * 8 ] && !b[ 82 + r * 8 ] )
				high = u32( 84 + r * 8 );
		if ( !high )
			return false;

		const bool bc        = out.m_format == DXGI_FORMAT_BC1_UNORM;
		const auto pitch     = [ & ]( const UINT m ) { const UINT w = std::max( out.m_width >> m, 1u ); return bc ? ( w + 3 ) / 4 * 8 : w * 8; };
		const auto rows      = [ & ]( const UINT m ) { const UINT h = std::max( out.m_height >> m, 1u ); return bc ? ( h + 3 ) / 4 : h; };
		const auto level     = [ & ]( const UINT m ) { return static_cast< std::size_t >( pitch( m ) ) * rows( m ); };
		const UINT slices    = out.m_frames * out.m_faces;
		out.m_data.assign( static_cast< std::size_t >( out.m_mips ) * slices, D3D11_SUBRESOURCE_DATA{ } );
		std::size_t at = high;
		for ( UINT m = out.m_mips; m-- > 0; )
			for ( UINT slice = 0; slice < slices; ++slice ) {
				if ( at + level( m ) > b.size( ) )
					return false;
				out.m_data[ m + slice * out.m_mips ] = { &b[ at ], pitch( m ), 0 };
				at += level( m );
			}
		return at == b.size( );
	}

	/* cube = frame 0 faces 0..5 ( vtf face order = d3d +x -x +y -y +z -z, source never reorders ), mask = 60 frame array */
	bool create_textures( )
	{
		for ( int i = 0; i < 2; ++i ) {
			std::vector< std::uint8_t > file{ };
			vtf_t vtf{ };
			const bool cube = i == 0;
			if ( !n_oldhuds::read_file( asset_path( i ), file ) || !parse_vtf( file, vtf ) || ( cube ? vtf.m_faces < 6 : vtf.m_faces != 1 ) ) {
				MESSAGE_INFO( "[f_materials] sheen draw: %s unreadable ( %s )", k_asset_names[ i ], asset_path( i ).c_str( ) );
				return false;
			}
			std::vector< D3D11_SUBRESOURCE_DATA > init{ };
			const UINT array = cube ? 6 : vtf.m_frames;
			for ( UINT slice = 0; slice < array; ++slice )
				for ( UINT m = 0; m < vtf.m_mips; ++m )
					init.push_back( vtf.m_data[ m + ( cube ? slice : slice * vtf.m_faces ) * vtf.m_mips ] );

			D3D11_TEXTURE2D_DESC desc{ };
			desc.Width      = vtf.m_width;
			desc.Height     = vtf.m_height;
			desc.MipLevels  = vtf.m_mips;
			desc.ArraySize  = array;
			desc.Format     = vtf.m_format;
			desc.SampleDesc = { 1, 0 };
			desc.Usage      = D3D11_USAGE_IMMUTABLE;
			desc.BindFlags  = D3D11_BIND_SHADER_RESOURCE;
			desc.MiscFlags  = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0u;
			ID3D11Texture2D* texture = nullptr;
			const bool ok = SUCCEEDED( g_device->CreateTexture2D( &desc, init.data( ), &texture ) ) &&
			                SUCCEEDED( g_device->CreateShaderResourceView( texture, nullptr, &g_tex[ i ] ) );
			safe_release( texture );
			MESSAGE_INFO( "[f_materials] sheen draw: %s %ux%u x%u mips %u %s", k_asset_names[ i ], vtf.m_width, vtf.m_height, array, vtf.m_mips,
			              ok ? "loaded" : "CREATE FAILED" );
			if ( !ok )
				return false;
		}

		D3D11_SAMPLER_DESC sampler{ };
		sampler.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.MaxLOD   = D3D11_FLOAT32_MAX;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		bool ok = SUCCEEDED( g_device->CreateSamplerState( &sampler, &g_sampler[ 0 ] ) );
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		ok = ok && SUCCEEDED( g_device->CreateSamplerState( &sampler, &g_sampler[ 1 ] ) );

		D3D11_BLEND_DESC blend{ };
		auto& b                  = blend.RenderTarget[ 0 ];
		b.BlendEnable            = TRUE;
		b.SrcBlend              = D3D11_BLEND_SRC_ALPHA;
		b.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
		b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		b.SrcBlendAlpha          = D3D11_BLEND_ZERO;
		b.DestBlendAlpha         = D3D11_BLEND_ONE;
		b.RenderTargetWriteMask  = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		return ok && SUCCEEDED( g_device->CreateBlendState( &blend, &g_sheen_blend ) );
	}

	bool create_objects( )
	{
		if ( !create_vs( "vs_sheen", &g_vs_sheen ) || !create_vs( "vs_bounds_hi", &g_vs_bounds[ 0 ] ) || !create_vs( "vs_bounds_lo", &g_vs_bounds[ 1 ] ) ||
		     !create_ps( "ps_sheen", &g_ps_sheen ) || !create_ps( "ps_bounds", &g_ps_bounds ) )
			return false;

		D3D11_BUFFER_DESC cb{ };
		cb.ByteWidth = sizeof( g_constants );
		cb.Usage     = D3D11_USAGE_DEFAULT;
		cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

		D3D11_BLEND_DESC max{ };
		auto& m                  = max.RenderTarget[ 0 ];
		m.BlendEnable            = TRUE;
		m.SrcBlend = m.DestBlend = m.SrcBlendAlpha = m.DestBlendAlpha = D3D11_BLEND_ONE;
		m.BlendOp = m.BlendOpAlpha = D3D11_BLEND_OP_MAX;
		m.RenderTargetWriteMask    = D3D11_COLOR_WRITE_ENABLE_ALL;

		D3D11_RASTERIZER_DESC raster{ };
		raster.FillMode        = D3D11_FILL_SOLID;
		raster.CullMode        = D3D11_CULL_NONE;
		raster.DepthClipEnable = FALSE;

		D3D11_DEPTH_STENCIL_DESC depth{ };

		// MAX blend on fp32 when the card blends it, else fp16 ( model units, 1/32 u steps at 64 u )
		UINT support            = 0;
		DXGI_FORMAT format      = DXGI_FORMAT_R32G32B32A32_FLOAT;
		if ( FAILED( g_device->CheckFormatSupport( format, &support ) ) || !( support & D3D11_FORMAT_SUPPORT_BLENDABLE ) ) {
			format  = DXGI_FORMAT_R16G16B16A16_FLOAT;
			g_clear = -65504.f;
		}
		D3D11_TEXTURE2D_DESC bounds{ };
		bounds.Width      = 2;
		bounds.Height     = 1;
		bounds.MipLevels  = 1;
		bounds.ArraySize  = 1;
		bounds.Format     = format;
		bounds.SampleDesc = { 1, 0 };
		bounds.Usage      = D3D11_USAGE_DEFAULT;
		bounds.BindFlags  = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

		return SUCCEEDED( g_device->CreateBuffer( &cb, nullptr, &g_cb ) ) && SUCCEEDED( g_device->CreateBlendState( &max, &g_max_blend ) ) &&
		       SUCCEEDED( g_device->CreateRasterizerState( &raster, &g_raster ) ) && SUCCEEDED( g_device->CreateDepthStencilState( &depth, &g_no_depth ) ) &&
		       SUCCEEDED( g_device->CreateTexture2D( &bounds, nullptr, &g_bounds ) ) &&
		       SUCCEEDED( g_device->CreateRenderTargetView( g_bounds, nullptr, &g_bounds_rtv ) ) &&
		       SUCCEEDED( g_device->CreateShaderResourceView( g_bounds, nullptr, &g_bounds_srv ) );
	}

	bool install( )
	{
		g_device = n_fx::device( );
		if ( !g_device || !create_objects( ) || !create_textures( ) ) {
			MESSAGE_INFO( "[f_materials] sheen draw: d3d11 objects failed, old uv band stays" );
			release_objects( );
			return false;
		}
		const bool ok = n_draw_hook::install( );
		MESSAGE_INFO( "[f_materials] sheen draw: %s", ok ? "ready" : "draw hook FAILED, old uv band stays" );
		return ok;
	}

	void forget( )
	{
		std::lock_guard lock( g_learn_lock );
		for ( auto& mark : g_mark )
			if ( ID3D11ShaderResourceView* const srv = mark.exchange( nullptr ) )
				srv->Release( );
		if ( ID3D11BlendState* const blend = g_blend.exchange( nullptr ) )
			blend->Release( );
	}

	/* learning: our markers = 1 mip 32x4 / 4x32 bgra8 textures, nothing else in cs2 ( or inner glow's 32x2 / 2x32 ) has those. both in
	   one draw = ours */
	bool scan( ID3D11DeviceContext* context )
	{
		constexpr UINT k_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
		ID3D11ShaderResourceView* views[ k_slots ]{ };
		context->PSGetShaderResources( 0, k_slots, views );

		int found[ 2 ] = { -1, -1 };
		for ( UINT slot = 0; slot < k_slots; ++slot ) {
			ID3D11ShaderResourceView* const view = views[ slot ];
			if ( !view )
				continue;
			D3D11_SHADER_RESOURCE_VIEW_DESC desc{ };
			view->GetDesc( &desc );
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
						              : texture.Width == 32 && texture.Height == 4  ? 0
						              : texture.Width == 4 && texture.Height == 32  ? 1
						                                                             : -1;
						if ( k >= 0 && found[ k ] < 0 )
							found[ k ] = static_cast< int >( slot );
					}
					resource->Release( );
				}
			}
		}

		bool learned = false;
		if ( found[ 0 ] >= 0 && found[ 1 ] >= 0 ) {
			std::lock_guard lock( g_learn_lock );
			if ( !g_mark[ 0 ].load( ) && g_active.load( ) ) {
				// first marker draw a context records is the real one ( a stale pair only follows it ): its blend state = the sheen mat's
				ID3D11BlendState* blend = nullptr;
				float factor[ 4 ]{ };
				UINT sample_mask = 0;
				context->OMGetBlendState( &blend, factor, &sample_mask );
				D3D11_BLEND_DESC desc{ };
				if ( blend )
					blend->GetDesc( &desc );
				const auto& rt = desc.RenderTarget[ 0 ];
				g_blend.store( blend ); // keeps the OMGetBlendState ref ( nullptr = default state, compared as such )
				for ( int k = 0; k < 2; ++k ) {
					ID3D11ShaderResourceView* const view = views[ found[ k ] ];
					view->AddRef( );
					g_slot[ k ].store( static_cast< UINT >( found[ k ] ) );
					g_mark[ k ].store( view, std::memory_order_release );
				}
				MESSAGE_INFO( "[f_materials] sheen draw: marker found, ps slots %d / %d, blend %s src %d dst %d op %d", found[ 0 ], found[ 1 ],
				              rt.BlendEnable ? "on" : "off", rt.SrcBlend, rt.DestBlend, rt.BlendOp );
			}
			learned = true;
		}
		for ( auto& view : views )
			safe_release( view );
		return learned;
	}

	bool identify( ID3D11DeviceContext* context )
	{
		ID3D11ShaderResourceView* const want[ 2 ] = { g_mark[ 0 ].load( std::memory_order_acquire ), g_mark[ 1 ].load( std::memory_order_acquire ) };
		if ( !want[ 0 ] || !want[ 1 ] )
			return g_scan.load( std::memory_order_relaxed ) && scan( context );

		// every draw of the game comes through here: one slot read rejects almost all
		for ( int k = 0; k < 2; ++k ) {
			ID3D11ShaderResourceView* bound = nullptr;
			context->PSGetShaderResources( g_slot[ k ].load( std::memory_order_relaxed ), 1, &bound );
			const bool same = bound == want[ k ];
			safe_release( bound );
			if ( !same )
				return false;
		}
		ID3D11PixelShader* shader = nullptr;
		context->PSGetShader( &shader, nullptr, nullptr );
		const bool has_shader = shader != nullptr;
		safe_release( shader );
		if ( !has_shader )
			return false;
		ID3D11BlendState* blend = nullptr;
		float factor[ 4 ]{ };
		UINT sample_mask = 0;
		context->OMGetBlendState( &blend, factor, &sample_mask );
		const bool same = blend == g_blend.load( std::memory_order_relaxed );
		safe_release( blend );
		return same;
	}

	/* pass 1: the draw as points into the 2x1 bounds target, MAX blend, twice ( max, -min ). game's om / rs / ia / shaders back after */
	void draw_bounds( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
	{
		ID3D11RenderTargetView* rtvs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{ };
		ID3D11DepthStencilView* dsv = nullptr;
		ID3D11BlendState* blend     = nullptr;
		float factor[ 4 ]{ };
		UINT sample_mask              = 0;
		ID3D11DepthStencilState* depth = nullptr;
		UINT stencil_ref              = 0;
		ID3D11RasterizerState* raster = nullptr;
		D3D11_VIEWPORT viewports[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{ };
		UINT viewport_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		D3D11_PRIMITIVE_TOPOLOGY topology{ };
		ID3D11VertexShader* vs   = nullptr;
		ID3D11PixelShader* ps    = nullptr;
		ID3D11GeometryShader* gs = nullptr;
		ID3D11HullShader* hs     = nullptr;
		ID3D11DomainShader* ds   = nullptr;

		context->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv );
		context->OMGetBlendState( &blend, factor, &sample_mask );
		context->OMGetDepthStencilState( &depth, &stencil_ref );
		context->RSGetState( &raster );
		context->RSGetViewports( &viewport_count, viewports );
		context->IAGetPrimitiveTopology( &topology );
		context->VSGetShader( &vs, nullptr, nullptr );
		context->PSGetShader( &ps, nullptr, nullptr );
		context->GSGetShader( &gs, nullptr, nullptr );
		context->HSGetShader( &hs, nullptr, nullptr );
		context->DSGetShader( &ds, nullptr, nullptr );

		const D3D11_VIEWPORT target{ 0.f, 0.f, 2.f, 1.f, 0.f, 1.f };
		context->OMSetRenderTargets( 1, &g_bounds_rtv, nullptr );
		context->OMSetBlendState( g_max_blend, nullptr, 0xffffffff );
		context->OMSetDepthStencilState( g_no_depth, 0 );
		context->RSSetState( g_raster );
		context->RSSetViewports( 1, &target );
		context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_POINTLIST );
		context->PSSetShader( g_ps_bounds, nullptr, 0 );
		context->GSSetShader( nullptr, nullptr, 0 );
		context->HSSetShader( nullptr, nullptr, 0 );
		context->DSSetShader( nullptr, nullptr, 0 );
		for ( ID3D11VertexShader* const shader : g_vs_bounds ) {
			context->VSSetShader( shader, nullptr, 0 );
			redraw( );
		}

		// back with the game's own count: trailing null slots would overlap om uavs bound after its rtvs
		UINT bound = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
		while ( bound && !rtvs[ bound - 1 ] )
			--bound;
		context->OMSetRenderTargets( bound, bound ? rtvs : nullptr, dsv );
		context->OMSetBlendState( blend, factor, sample_mask );
		context->OMSetDepthStencilState( depth, stencil_ref );
		context->RSSetState( raster );
		context->RSSetViewports( viewport_count, viewports );
		context->IASetPrimitiveTopology( topology );
		context->VSSetShader( vs, nullptr, 0 );
		context->PSSetShader( ps, nullptr, 0 );
		context->GSSetShader( gs, nullptr, 0 );
		context->HSSetShader( hs, nullptr, 0 );
		context->DSSetShader( ds, nullptr, 0 );

		for ( auto& rtv : rtvs )
			safe_release( rtv );
		safe_release( dsv );
		safe_release( blend );
		safe_release( depth );
		safe_release( raster );
		safe_release( vs );
		safe_release( ps );
		safe_release( gs );
		safe_release( hs );
		safe_release( ds );
	}

	/* pass 2: the game's targets / depth, tf2's blend, own vs + ps, bounds at vs t20, cube + mask at ps t0 / t1, constants at vs / ps b6 */
	void draw_sheen( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
	{
		ID3D11VertexShader* vs     = nullptr;
		ID3D11PixelShader* ps      = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		ID3D11Buffer* vs_cb        = nullptr;
		ID3D11Buffer* ps_cb        = nullptr;
		ID3D11ShaderResourceView* ps_srv[ 2 ]{ };
		ID3D11SamplerState* ps_sampler[ 2 ]{ };
		ID3D11BlendState* blend = nullptr;
		float factor[ 4 ]{ };
		UINT sample_mask = 0;
		context->PSGetShaderResources( 0, 2, ps_srv );
		context->PSGetSamplers( 0, 2, ps_sampler );
		context->OMGetBlendState( &blend, factor, &sample_mask );
		context->VSGetShader( &vs, nullptr, nullptr );
		context->PSGetShader( &ps, nullptr, nullptr );
		context->VSGetShaderResources( 20, 1, &srv );
		context->VSGetConstantBuffers( 6, 1, &vs_cb );
		context->PSGetConstantBuffers( 6, 1, &ps_cb );

		context->VSSetShader( g_vs_sheen, nullptr, 0 );
		context->PSSetShader( g_ps_sheen, nullptr, 0 );
		context->VSSetShaderResources( 20, 1, &g_bounds_srv );
		context->VSSetConstantBuffers( 6, 1, &g_cb );
		context->PSSetConstantBuffers( 6, 1, &g_cb );
		context->PSSetShaderResources( 0, 2, g_tex );
		context->PSSetSamplers( 0, 2, g_sampler );
		context->OMSetBlendState( g_sheen_blend, nullptr, 0xffffffff );
		redraw( );

		context->VSSetShader( vs, nullptr, 0 );
		context->PSSetShader( ps, nullptr, 0 );
		context->VSSetShaderResources( 20, 1, &srv );
		context->VSSetConstantBuffers( 6, 1, &vs_cb );
		context->PSSetConstantBuffers( 6, 1, &ps_cb );
		context->PSSetShaderResources( 0, 2, ps_srv );
		context->PSSetSamplers( 0, 2, ps_sampler );
		context->OMSetBlendState( blend, factor, sample_mask );

		for ( auto& view : ps_srv )
			safe_release( view );
		for ( auto& sampler : ps_sampler )
			safe_release( sampler );
		safe_release( blend );
		safe_release( vs );
		safe_release( ps );
		safe_release( srv );
		safe_release( vs_cb );
		safe_release( ps_cb );
	}

	bool write_markers( )
	{
		const bool ok = n_inner_glow::write_loose( "materials/botox/sheen_mark_color.vtex_c", n_inner_glow_vtex::k_mark_sheen_color,
		                                           sizeof( n_inner_glow_vtex::k_mark_sheen_color ) ) &&
		                n_inner_glow::write_loose( "materials/botox/sheen_mark_mask.vtex_c", n_inner_glow_vtex::k_mark_sheen_mask,
		                                           sizeof( n_inner_glow_vtex::k_mark_sheen_mask ) );
		MESSAGE_INFO( "[f_materials] sheen draw: marker vtex_c %s", ok ? "ok" : "WRITE FAILED" );
		return ok;
	}
}

void n_sheen_draw::publish( const bool on, const float delay, const float ( &tint )[ 4 ], const bool normal, const float env )
{
	if ( on && !g_assets.load( ) && !g_ctx.m_unloading ) {
		g_assets.store( 1 );
		g_fetch = std::thread( fetch );
	}
	const float constants[ 12 ] = { k_sweep + std::clamp( delay, 0.f, 10.f ), k_frames, 0.f, 0.f, normal ? std::clamp( env, 0.f, 10.f ) : k_stock_env,
	                               normal ? 1.f : 0.f, std::clamp( tint[ 3 ], 0.f, 1.f ), 0.f, tint[ 0 ], tint[ 1 ], tint[ 2 ], 1.f };
	std::lock_guard lock( g_settings_lock );
	g_on = on;
	if ( std::memcmp( constants, g_constants, sizeof( constants ) ) ) {
		std::memcpy( g_constants, constants, sizeof( constants ) );
		g_dirty = true;
	}
}

void n_sheen_draw::generated( const int owner )
{
	g_generated.fetch_add( 1, std::memory_order_relaxed );
	g_owner.store( owner, std::memory_order_relaxed );
}

bool n_sheen_draw::ok( )
{
	return g_install.load( std::memory_order_relaxed ) > 0 && !g_failed.load( std::memory_order_relaxed ) && marker_texture( false );
	// install waits for the botox-assets files ( g_assets 2 ); a failed fetch never installs = old mat
}

const char* n_sheen_draw::marker_texture( const bool mask )
{
	static const bool written = write_markers( );
	return written ? k_mark_path[ mask ? 1 : 0 ] : nullptr;
}

void n_sheen_draw::run( n_fx::frame_t& frame )
{
	bool on = false, dirty = false;
	float constants[ 12 ]{ };
	{
		std::lock_guard lock( g_settings_lock );
		on    = g_on;
		dirty = g_dirty;
		std::memcpy( constants, g_constants, sizeof( constants ) );
		g_dirty = false;
	}

	if ( on && !g_install.load( ) && g_assets.load( ) == 2 ) {
		g_install.store( install( ) ? 1 : -1 );
		dirty = true;
	}
	if ( on && !g_was_on && g_failed.exchange( false ) )
		MESSAGE_INFO( "[f_materials] sheen draw: toggled back on, marker scan retried" );
	const bool turned_on = on && !g_was_on;
	g_was_on             = on;
	const bool active = on && g_install.load( ) > 0 && !g_failed.load( );
	g_active.store( active );
	if ( g_install.load( ) <= 0 )
		return;

	if ( dirty )
		frame.m_context->UpdateSubresource( g_cb, 0, nullptr, constants, 0, 0 );

	/* new hud weapon ( or off ): bounds start over, the first frame of it draws no band */
	const int owner = g_owner.load( std::memory_order_relaxed );
	const bool reset = owner != g_last_owner || turned_on;
	g_last_owner     = owner;
	if ( reset || !active ) {
		const float clear[ 4 ] = { g_clear, g_clear, g_clear, g_clear };
		frame.m_context->ClearRenderTargetView( g_bounds_rtv, clear );
	}

	/* scan budget: 5 s of frames with sheen prims generated and no marker seen = old mat ( time, not frames: vtex load ). learned + unseen
	   1800 such frames = the view changed, learn again */
	const int generated = g_generated.exchange( 0 );
	const int hits      = g_hits.exchange( 0 );
	const bool learned  = g_mark[ 0 ].load( ) != nullptr;
	if ( active && generated > 0 ) {
		if ( learned ) {
			g_scan_since = 0;
			g_idle_frames = hits ? 0 : g_idle_frames + 1;
			if ( g_idle_frames >= 1800 ) {
				forget( );
				g_idle_frames = 0;
				MESSAGE_INFO( "[f_materials] sheen draw: marker unseen 1800 frames, learning again" );
			}
		}
		else if ( !g_scan_since )
			g_scan_since = GetTickCount64( );
		else if ( GetTickCount64( ) - g_scan_since > 5000 ) {
			g_scan_since = 0;
			g_failed.store( true );
			MESSAGE_INFO( "[f_materials] sheen draw: marker not seen in 5 s of sheen prims ( vtex load / material / view format? ), old uv band" );
		}
	}
	g_scan.store( active && !g_mark[ 0 ].load( ) );

	static int s_log = 0;
	if ( active && ++s_log % 600 == 1 )
		MESSAGE_INFO( "[f_materials] sheen draw: marker %s, %d sheen draws last frame, %d generates", learned ? "found" : "not found", hits, generated );
}

void n_sheen_draw::release( )
{
	if ( g_fetch.joinable( ) )
		g_fetch.join( );
	g_active.store( false );
	g_scan.store( false );
	n_draw_hook::release( );
	forget( );
	release_objects( );
	g_install.store( -1 );
}

bool n_sheen_draw::replace( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw )
{
	if ( !g_active.load( std::memory_order_acquire ) || !identify( context ) )
		return false;
	draw_bounds( context, redraw );
	draw_sheen( context, redraw );
	g_hits.fetch_add( 1, std::memory_order_relaxed );
	return true;
}
