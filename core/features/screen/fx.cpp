#include "fx.h"

#include "../../../ext/imgui/imgui.h"
#include "../../config/console.h"
#include "../../utils/utils.h"

#include <Windows.h>
#include <d3dcompiler.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <unordered_map>

namespace
{
	constexpr UINT k_constant_rows = 96; /* c0..c31 + cx */

	const char k_prelude[] = "#define COLOR0 SV_Target\n"
	                         "Texture2D s0:register(t0);Texture2D s1:register(t1);Texture2D s2:register(t2);Texture2D s3:register(t3);"
	                         "Texture2D s4:register(t4);Texture2D s5:register(t5);Texture2D s6:register(t6);Texture2D s7:register(t7);"
	                         "SamplerState fx_linear:register(s0);SamplerState fx_point:register(s1);\n"
	                         "#define tex2Dlod(t,q) t.SampleLevel(fx_linear,(q).xy,(q).w)\n"
	                         "#define tex2D(t,uv) t.SampleLevel(fx_linear,(uv),0)\n"
	                         "#define tex2Dpt(t,uv) t.SampleLevel(fx_point,(uv),0)\n"
	                         "cbuffer fx_cb:register(b0){float4 c0,c1,c2,c3,c4,c5,c6,c7,c8,c9,c10,c11,c12,c13,c14,c15,c16,c17,c18,c19,c20,c21,c22,c23,"
	                         "c24,c25,c26,c27,c28,c29,c30,c31;float4 cx[64];};\n";

	/* uv first: a pixel shader reading only TEXCOORD0 matches without declaring SV_Position */
	const char k_vertex[] = "void main(uint id:SV_VertexID,out float2 uv:TEXCOORD0,out float4 pos:SV_Position){"
	                        "uv=float2((id<<1)&2,id&2);pos=float4(uv*float2(2,-2)+float2(-1,1),0,1);}";

	ID3D11Device* g_device         = nullptr;
	ID3D11DeviceContext* g_context = nullptr;

	ID3D11DeviceContext* g_pass_context = nullptr;

	ID3D11VertexShader* g_vertex_shader = nullptr;
	ID3D11SamplerState* g_linear        = nullptr;
	ID3D11SamplerState* g_point         = nullptr;
	ID3D11RasterizerState* g_raster     = nullptr;
	ID3D11DepthStencilState* g_no_depth = nullptr;
	ID3D11BlendState* g_blend[ 3 ]{ };
	ID3D11Buffer* g_constants = nullptr;

	n_fx::target_t g_copy{ };

	std::atomic< long long > g_last_view{ 0 };
	long long g_last_frame = 0;

	struct shader_entry_t {
		std::atomic< int > m_state{ 0 }; /* 0 compiling, 1 blob ready, 2 failed */
		ID3DBlob* m_blob             = nullptr;
		ID3D11PixelShader* m_shader  = nullptr;
	};

	std::mutex g_shader_lock{ };
	std::unordered_map< std::string, std::shared_ptr< shader_entry_t > > g_shaders{ };
	std::atomic< int > g_compiling{ 0 };

	template< class T >
	void safe_release( T*& object )
	{
		if ( object ) {
			object->Release( );
			object = nullptr;
		}
	}

	long long ticks( )
	{
		LARGE_INTEGER value{ };
		QueryPerformanceCounter( &value );
		return value.QuadPart;
	}

	double tick_seconds( const long long delta )
	{
		static const long long frequency = [ ] {
			LARGE_INTEGER value{ };
			QueryPerformanceFrequency( &value );
			return value.QuadPart;
		}( );
		return static_cast< double >( delta ) / static_cast< double >( frequency );
	}

	/* raw reads ( d3d9 SRGBTEXTURE off ): typeless resource, unorm / float views */
	DXGI_FORMAT resource_format( const DXGI_FORMAT format )
	{
		switch ( format ) {
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
		case DXGI_FORMAT_R10G10B10A2_UNORM:
		case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_TYPELESS;
		case DXGI_FORMAT_R16G16B16A16_FLOAT:
		case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
		default: return format;
		}
	}

	DXGI_FORMAT view_format( const DXGI_FORMAT format )
	{
		switch ( resource_format( format ) ) {
		case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
		case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
		case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
		case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
		default: return format;
		}
	}

	bool create_common( )
	{
		ID3DBlob* code   = nullptr;
		ID3DBlob* errors = nullptr;

		const n_fx::compile_fn compile = n_fx::compiler( );
		if ( !compile ) {
			MESSAGE_ERROR( "[f_screen] d3dcompiler_47.dll / D3DCompile missing, screen passes off" );
			return false;
		}

		if ( FAILED( compile( k_vertex, sizeof( k_vertex ) - 1, "fx_vs", nullptr, nullptr, "main", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code,
		                         &errors ) ) ) {
			if ( errors )
				g_console.print< n_console::log_level::WARNING >( static_cast< const char* >( errors->GetBufferPointer( ) ) );
			safe_release( errors );
			safe_release( code );
			return false;
		}

		safe_release( errors );
		const HRESULT vs = g_device->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &g_vertex_shader );
		code->Release( );
		if ( FAILED( vs ) )
			return false;

		D3D11_SAMPLER_DESC sampler{ };
		sampler.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampler.MaxLOD   = D3D11_FLOAT32_MAX;

		D3D11_RASTERIZER_DESC raster{ };
		raster.FillMode = D3D11_FILL_SOLID;
		raster.CullMode = D3D11_CULL_NONE;

		D3D11_DEPTH_STENCIL_DESC depth{ };

		D3D11_BLEND_DESC blend{ };
		blend.RenderTarget[ 0 ].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

		D3D11_BLEND_DESC add = blend;
		auto& a              = add.RenderTarget[ 0 ];
		a.BlendEnable        = TRUE;
		a.SrcBlend = a.SrcBlendAlpha = D3D11_BLEND_ONE;
		a.DestBlend                  = D3D11_BLEND_SRC_ALPHA;
		a.DestBlendAlpha             = D3D11_BLEND_SRC_ALPHA;
		a.BlendOp = a.BlendOpAlpha = D3D11_BLEND_OP_ADD;

		D3D11_BLEND_DESC alpha = blend;
		auto& b                = alpha.RenderTarget[ 0 ];
		b.BlendEnable          = TRUE;
		b.SrcBlend             = D3D11_BLEND_SRC_ALPHA;
		b.DestBlend            = D3D11_BLEND_INV_SRC_ALPHA;
		b.SrcBlendAlpha        = D3D11_BLEND_ZERO;
		b.DestBlendAlpha       = D3D11_BLEND_ONE;
		b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD;

		D3D11_BUFFER_DESC buffer{ };
		buffer.ByteWidth      = k_constant_rows * 16;
		buffer.Usage          = D3D11_USAGE_DYNAMIC;
		buffer.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
		buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		D3D11_SAMPLER_DESC point = sampler;
		point.Filter             = D3D11_FILTER_MIN_MAG_MIP_POINT;

		return SUCCEEDED( g_device->CreateSamplerState( &sampler, &g_linear ) ) && SUCCEEDED( g_device->CreateSamplerState( &point, &g_point ) ) && SUCCEEDED( g_device->CreateRasterizerState( &raster, &g_raster ) ) &&
		       SUCCEEDED( g_device->CreateDepthStencilState( &depth, &g_no_depth ) ) &&
		       SUCCEEDED( g_device->CreateBlendState( &blend, &g_blend[ 0 ] ) ) && SUCCEEDED( g_device->CreateBlendState( &add, &g_blend[ 1 ] ) ) &&
		       SUCCEEDED( g_device->CreateBlendState( &alpha, &g_blend[ 2 ] ) ) && SUCCEEDED( g_device->CreateBuffer( &buffer, nullptr, &g_constants ) );
	}

	void release_common( )
	{
		safe_release( g_vertex_shader );
		safe_release( g_linear );
		safe_release( g_point );
		safe_release( g_raster );
		safe_release( g_no_depth );
		for ( auto& blend : g_blend )
			safe_release( blend );
		safe_release( g_constants );
	}
}

bool n_fx::target_t::ensure( ID3D11Device* device, const UINT width, const UINT height, const DXGI_FORMAT format )
{
	const DXGI_FORMAT resource = resource_format( format );

	if ( this->m_texture && this->m_width == width && this->m_height == height && this->m_format == resource )
		return true;

	this->release( );

	D3D11_TEXTURE2D_DESC desc{ };
	desc.Width            = width ? width : 1;
	desc.Height           = height ? height : 1;
	desc.MipLevels        = 1;
	desc.ArraySize        = 1;
	desc.Format           = resource;
	desc.SampleDesc.Count = 1;
	desc.Usage            = D3D11_USAGE_DEFAULT;
	desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

	D3D11_RENDER_TARGET_VIEW_DESC rtv{ };
	rtv.Format        = view_format( format );
	rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

	D3D11_SHADER_RESOURCE_VIEW_DESC srv{ };
	srv.Format              = view_format( format );
	srv.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = 1;

	if ( FAILED( device->CreateTexture2D( &desc, nullptr, &this->m_texture ) ) || FAILED( device->CreateRenderTargetView( this->m_texture, &rtv, &this->m_rtv ) ) ||
	     FAILED( device->CreateShaderResourceView( this->m_texture, &srv, &this->m_srv ) ) ) {
		this->release( );
		return false;
	}

	this->m_width  = desc.Width;
	this->m_height = desc.Height;
	this->m_format = resource;
	return true;
}

void n_fx::target_t::release( )
{
	safe_release( this->m_srv );
	safe_release( this->m_rtv );
	safe_release( this->m_texture );
	this->m_width = this->m_height = 0;
	this->m_format                 = DXGI_FORMAT_UNKNOWN;
}

n_fx::state_guard_t::state_guard_t( ID3D11DeviceContext* context ) : m_context( context )
{
	context->OMGetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, this->m_rtvs, &this->m_dsv );
	context->OMGetBlendState( &this->m_blend, this->m_blend_factor, &this->m_sample_mask );
	context->OMGetDepthStencilState( &this->m_depth, &this->m_stencil_ref );
	context->RSGetState( &this->m_raster );
	this->m_viewport_count = this->m_scissor_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
	context->RSGetViewports( &this->m_viewport_count, this->m_viewports );
	context->RSGetScissorRects( &this->m_scissor_count, this->m_scissors );
	context->VSGetShader( &this->m_vs, nullptr, nullptr );
	context->PSGetShader( &this->m_ps, nullptr, nullptr );
	context->GSGetShader( &this->m_gs, nullptr, nullptr );
	context->HSGetShader( &this->m_hs, nullptr, nullptr );
	context->DSGetShader( &this->m_ds, nullptr, nullptr );
	context->PSGetConstantBuffers( 0, 1, &this->m_ps_cb );
	context->PSGetShaderResources( 0, k_srv_slots, this->m_ps_srv );
	context->PSGetSamplers( 0, 2, this->m_ps_sampler );
	context->IAGetInputLayout( &this->m_layout );
	context->IAGetPrimitiveTopology( &this->m_topology );
	context->IAGetVertexBuffers( 0, 1, &this->m_vb, &this->m_vb_stride, &this->m_vb_offset );
	context->IAGetIndexBuffer( &this->m_ib, &this->m_ib_format, &this->m_ib_offset );
}

n_fx::state_guard_t::~state_guard_t( )
{
	ID3D11DeviceContext* const context = this->m_context;

	ID3D11ShaderResourceView* const none[ k_srv_slots ]{ };
	context->PSSetShaderResources( 0, k_srv_slots, none );

	context->OMSetRenderTargets( D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, this->m_rtvs, this->m_dsv );
	context->OMSetBlendState( this->m_blend, this->m_blend_factor, this->m_sample_mask );
	context->OMSetDepthStencilState( this->m_depth, this->m_stencil_ref );
	context->RSSetState( this->m_raster );
	context->RSSetViewports( this->m_viewport_count, this->m_viewports );
	context->RSSetScissorRects( this->m_scissor_count, this->m_scissors );
	context->VSSetShader( this->m_vs, nullptr, 0 );
	context->PSSetShader( this->m_ps, nullptr, 0 );
	context->GSSetShader( this->m_gs, nullptr, 0 );
	context->HSSetShader( this->m_hs, nullptr, 0 );
	context->DSSetShader( this->m_ds, nullptr, 0 );
	context->PSSetConstantBuffers( 0, 1, &this->m_ps_cb );
	context->PSSetShaderResources( 0, k_srv_slots, this->m_ps_srv );
	context->PSSetSamplers( 0, 2, this->m_ps_sampler );
	context->IASetInputLayout( this->m_layout );
	context->IASetPrimitiveTopology( this->m_topology );
	context->IASetVertexBuffers( 0, 1, &this->m_vb, &this->m_vb_stride, &this->m_vb_offset );
	context->IASetIndexBuffer( this->m_ib, this->m_ib_format, this->m_ib_offset );

	for ( auto& rtv : this->m_rtvs )
		safe_release( rtv );
	safe_release( this->m_dsv );
	safe_release( this->m_blend );
	safe_release( this->m_depth );
	safe_release( this->m_raster );
	safe_release( this->m_vs );
	safe_release( this->m_ps );
	safe_release( this->m_gs );
	safe_release( this->m_hs );
	safe_release( this->m_ds );
	safe_release( this->m_ps_cb );
	for ( auto& srv : this->m_ps_srv )
		safe_release( srv );
	for ( auto& sampler : this->m_ps_sampler )
		safe_release( sampler );
	safe_release( this->m_layout );
	safe_release( this->m_vb );
	safe_release( this->m_ib );
}

bool n_fx::acquire( )
{
	if ( g_device )
		return g_vertex_shader != nullptr;

	if ( !ImGui::GetCurrentContext( ) )
		return false;

	/* font view exists after ImGui_ImplDX11_NewFrame, on_render runs after it */
	auto* const font = static_cast< ID3D11ShaderResourceView* >( ImGui::GetIO( ).Fonts->TexID );
	if ( !font )
		return false;

	font->GetDevice( &g_device );
	if ( !g_device )
		return false;

	g_device->GetImmediateContext( &g_context );

	if ( !create_common( ) ) {
		g_console.print< n_console::log_level::WARNING >( "screen fx: d3d11 setup failed, screen passes off" );
		release_common( );
		return false;
	}

	return true;
}

ID3D11Device* n_fx::device( )
{
	return g_device;
}

ID3D11DeviceContext* n_fx::context( )
{
	return g_context;
}

namespace
{
	n_fx::target_t g_resolved{ };
	const std::string k_write_back = "float4 main(float2 uv:TEXCOORD0,float4 pos:SV_Position):COLOR0{return s0.Load(int3(pos.xy,0));}";

	/* aa on: the game's target is msaa, no pass can read or copy it. resolve once, passes run on the 1x copy ( csgo frame_copy.h ).
	   anything missing = m_rtv stays the msaa one and fill_frame turns the frame down */
	void resolve_msaa( n_fx::frame_t& frame, ID3D11DeviceContext* context )
	{
		ID3D11Resource* resource = nullptr;
		ID3D11Texture2D* texture = nullptr;
		frame.m_rtv->GetResource( &resource );
		if ( resource ) {
			resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) );
			resource->Release( );
		}
		if ( !texture )
			return;

		D3D11_TEXTURE2D_DESC desc{ };
		texture->GetDesc( &desc );
		frame.m_samples = desc.SampleDesc.Count;

		if ( desc.SampleDesc.Count > 1 && desc.ArraySize == 1 && n_fx::pixel_shader( k_write_back ) &&
		     g_resolved.ensure( g_device, desc.Width, desc.Height, desc.Format ) ) {
			/* raw view: bits go back as they came. made per frame, a kept one would pin the game's texture over a resize */
			D3D11_RENDER_TARGET_VIEW_DESC view{ };
			view.Format        = view_format( desc.Format );
			view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
			if ( SUCCEEDED( g_device->CreateRenderTargetView( texture, &view, &frame.m_msaa ) ) ) {
				const bool typed = desc.Format != resource_format( desc.Format );
				context->ResolveSubresource( g_resolved.m_texture, 0, texture, 0, typed ? desc.Format : view.Format );
				frame.m_rtv->Release( );
				frame.m_rtv = g_resolved.m_rtv;
				frame.m_rtv->AddRef( );
			}
		}
		texture->Release( );
	}

	/* frame.m_rtv holds a ref on entry */
	bool fill_frame( n_fx::frame_t& frame, ID3D11DeviceContext* context )
	{
		ID3D11Resource* resource = nullptr;
		frame.m_rtv->GetResource( &resource );
		if ( resource ) {
			resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &frame.m_back ) );
			resource->Release( );
		}

		if ( !frame.m_back ) {
			n_fx::end_frame( frame );
			return false;
		}

		D3D11_TEXTURE2D_DESC desc{ };
		frame.m_back->GetDesc( &desc );

		/* swap chains are never msaa ( flip model ), the hud point's msaa target came through resolve_msaa */
		if ( desc.SampleDesc.Count != 1 ) {
			n_fx::end_frame( frame );
			return false;
		}

		frame.m_device  = g_device;
		frame.m_context = context;
		frame.m_width   = desc.Width;
		frame.m_height  = desc.Height;
		g_pass_context  = context;

		if ( desc.Height )
			n_fx::g_aspect = static_cast< float >( desc.Width ) / static_cast< float >( desc.Height );

		return true;
	}
}

bool n_fx::begin_frame( frame_t& frame )
{
	if ( !acquire( ) )
		return false;

	g_context->OMGetRenderTargets( 1, &frame.m_rtv, nullptr );
	if ( !frame.m_rtv )
		return false;

	if ( !fill_frame( frame, g_context ) )
		return false;

	const long long now = ticks( );
	frame.m_delta       = g_last_frame ? static_cast< float >( tick_seconds( now - g_last_frame ) ) : 0.f;
	g_last_frame        = now;
	return true;
}

bool n_fx::begin_frame( frame_t& frame, ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv )
{
	frame.m_rtv = rtv;
	resolve_msaa( frame, context );
	return fill_frame( frame, context );
}

void n_fx::end_frame( frame_t& frame )
{
	if ( frame.m_msaa && frame.m_width )
		draw( pixel_shader( k_write_back ), frame.m_msaa, frame.m_width, frame.m_height, { g_resolved.m_srv }, nullptr, 0 );
	safe_release( frame.m_msaa );
	safe_release( frame.m_back );
	safe_release( frame.m_rtv );
	g_pass_context = nullptr;
}

ID3D11DeviceContext* n_fx::pass_context( )
{
	return g_pass_context ? g_pass_context : g_context;
}

n_fx::compile_fn n_fx::compiler( )
{
	static const compile_fn fn = [ ]( ) -> compile_fn {
		HMODULE module = GetModuleHandleW( L"d3dcompiler_47.dll" );
		if ( !module )
			module = LoadLibraryW( L"d3dcompiler_47.dll" );
		return module ? reinterpret_cast< compile_fn >( GetProcAddress( module, "D3DCompile" ) ) : nullptr;
	}( );
	return fn;
}

namespace
{
	constexpr int k_gpu_ring  = 4;
	constexpr int k_gpu_marks = 24;

	struct gpu_slot_t {
		ID3D11Query* m_disjoint = nullptr;
		ID3D11Query* m_stamp[ k_gpu_marks + 1 ]{ };
		const char* m_name[ k_gpu_marks + 1 ]{ };
		int m_marks     = 0;
		bool m_disjoint_open = false;
		bool m_pending       = false;
	};

	gpu_slot_t g_gpu[ k_gpu_ring ]{ };
	int g_gpu_frame = 0;

	struct gpu_total_t {
		const char* m_name = nullptr;
		double m_ms        = 0.0;
		int m_count        = 0;
	};
	gpu_total_t g_gpu_total[ k_gpu_marks ]{ };
	long long g_gpu_last_log = 0;

	gpu_slot_t& gpu_current( )
	{
		return g_gpu[ g_gpu_frame % k_gpu_ring ];
	}

	ID3D11Query* gpu_query( ID3D11Query*& query, const D3D11_QUERY type )
	{
		if ( !query && g_device ) {
			const D3D11_QUERY_DESC desc{ type, 0 };
			g_device->CreateQuery( &desc, &query );
		}
		return query;
	}
}

void n_fx::gpu_mark( const char* name )
{
	gpu_slot_t& slot = gpu_current( );
	ID3D11DeviceContext* const context = pass_context( );
	if ( !context || !slot.m_disjoint_open || slot.m_marks > k_gpu_marks )
		return;

	if ( ID3D11Query* const stamp = gpu_query( slot.m_stamp[ slot.m_marks ], D3D11_QUERY_TIMESTAMP ) ) {
		context->End( stamp );
		slot.m_name[ slot.m_marks++ ] = name;
	}
}

/* immediate context, once per Present ( lock held ). closes this frame's disjoint, reads the one k_gpu_ring - 1 frames old */
void n_fx::gpu_present( )
{
	if ( !g_context )
		return;

	{
		gpu_slot_t& slot = gpu_current( );
		if ( slot.m_disjoint_open ) {
			g_context->End( slot.m_disjoint );
			slot.m_disjoint_open = false;
			slot.m_pending       = slot.m_marks > 1;
		}
	}

	++g_gpu_frame;

	gpu_slot_t& old = gpu_current( );
	if ( old.m_pending ) {
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{ };
		UINT64 stamps[ k_gpu_marks + 1 ]{ };
		bool ready = g_context->GetData( old.m_disjoint, &disjoint, sizeof( disjoint ), D3D11_ASYNC_GETDATA_DONOTFLUSH ) == S_OK;
		for ( int i = 0; ready && i < old.m_marks; ++i )
			ready = g_context->GetData( old.m_stamp[ i ], &stamps[ i ], sizeof( UINT64 ), D3D11_ASYNC_GETDATA_DONOTFLUSH ) == S_OK;

		if ( ready && !disjoint.Disjoint && disjoint.Frequency ) {
			for ( int i = 1; i < old.m_marks; ++i ) {
				const double ms = static_cast< double >( stamps[ i ] - stamps[ i - 1 ] ) * 1000.0 / static_cast< double >( disjoint.Frequency );
				for ( auto& total : g_gpu_total ) {
					if ( !total.m_name || total.m_name == old.m_name[ i ] ) {
						total.m_name = old.m_name[ i ];
						total.m_ms += ms;
						++total.m_count;
						break;
					}
				}
			}
		}
	}
	old.m_pending = false;
	old.m_marks   = 0;

	if ( gpu_query( old.m_disjoint, D3D11_QUERY_TIMESTAMP_DISJOINT ) ) {
		g_context->Begin( old.m_disjoint );
		old.m_disjoint_open = true;
	}

	const long long now = ticks( );
	if ( g_gpu_last_log && tick_seconds( now - g_gpu_last_log ) < 5.0 )
		return;
	g_gpu_last_log = now;

	std::string line;
	for ( auto& total : g_gpu_total ) {
		if ( !total.m_name )
			break;
		if ( total.m_count ) {
			char part[ 64 ];
			snprintf( part, sizeof( part ), " %s %.3f", total.m_name, total.m_ms / total.m_count );
			line += part;
		}
		total = { };
	}
	if ( !line.empty( ) )
		MESSAGE_INFO( "[f_screen] gpu ms:%s", line.c_str( ) );
}

ID3D11ShaderResourceView* n_fx::grab( ID3D11DeviceContext* context, ID3D11Texture2D* source, target_t& copy )
{
	D3D11_TEXTURE2D_DESC desc{ };
	source->GetDesc( &desc );

	if ( desc.SampleDesc.Count != 1 || !copy.ensure( g_device, desc.Width, desc.Height, desc.Format ) )
		return nullptr;

	context->CopyResource( copy.m_texture, source );
	return copy.m_srv;
}

ID3D11ShaderResourceView* n_fx::grab( frame_t& frame )
{
	return grab( frame.m_context, frame.m_back, g_copy );
}

void n_fx::prefetch( const std::string& body )
{
	std::shared_ptr< shader_entry_t > entry;

	{
		std::lock_guard lock( g_shader_lock );
		auto& slot = g_shaders[ body ];
		if ( slot )
			return;
		slot  = std::make_shared< shader_entry_t >( );
		entry = slot;
	}

	++g_compiling;

	std::thread( [ entry, source = std::string( k_prelude ) + body ] {
		ID3DBlob* code   = nullptr;
		ID3DBlob* errors = nullptr;

		const n_fx::compile_fn compile = n_fx::compiler( );
		const HRESULT result = compile ? compile( source.c_str( ), source.size( ), "fx_ps", nullptr, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
		                                             &code, &errors )
		                                 : E_FAIL;

		if ( FAILED( result ) || !code ) {
			if ( errors )
				g_console.print< n_console::log_level::WARNING >( static_cast< const char* >( errors->GetBufferPointer( ) ) );
			safe_release( code );
			entry->m_state = 2;
		}
		else {
			entry->m_blob  = code;
			entry->m_state = 1;
		}

		safe_release( errors );
		--g_compiling;
	} ).detach( );
}

ID3D11PixelShader* n_fx::pixel_shader( const std::string& body )
{
	std::shared_ptr< shader_entry_t > entry;

	{
		std::lock_guard lock( g_shader_lock );
		if ( const auto found = g_shaders.find( body ); found != g_shaders.end( ) )
			entry = found->second;
	}

	if ( !entry ) {
		prefetch( body );
		return nullptr;
	}

	if ( entry->m_shader || entry->m_state != 1 || !g_device )
		return entry->m_shader;

	if ( FAILED( g_device->CreatePixelShader( entry->m_blob->GetBufferPointer( ), entry->m_blob->GetBufferSize( ), nullptr, &entry->m_shader ) ) ) {
		entry->m_shader = nullptr;
		entry->m_state  = 2;
	}

	safe_release( entry->m_blob );
	return entry->m_shader;
}

void n_fx::draw( ID3D11PixelShader* shader, ID3D11RenderTargetView* target, const UINT width, const UINT height,
                 const std::initializer_list< ID3D11ShaderResourceView* > srvs, const float* constants, const UINT rows, const e_blend blend )
{
	ID3D11DeviceContext* const context = n_fx::pass_context( );

	D3D11_MAPPED_SUBRESOURCE mapped{ };
	if ( SUCCEEDED( context->Map( g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) ) {
		std::memset( mapped.pData, 0, k_constant_rows * 16 );
		if ( constants )
			std::memcpy( mapped.pData, constants, ( rows < k_constant_rows ? rows : k_constant_rows ) * 16 );
		context->Unmap( g_constants, 0 );
	}

	ID3D11ShaderResourceView* const none[ k_srv_slots ]{ };
	context->PSSetShaderResources( 0, k_srv_slots, none );

	const D3D11_VIEWPORT viewport{ 0.f, 0.f, static_cast< float >( width ), static_cast< float >( height ), 0.f, 1.f };
	const float factor[ 4 ]{ };

	context->IASetInputLayout( nullptr );
	context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
	context->VSSetShader( g_vertex_shader, nullptr, 0 );
	context->GSSetShader( nullptr, nullptr, 0 );
	context->HSSetShader( nullptr, nullptr, 0 );
	context->DSSetShader( nullptr, nullptr, 0 );
	context->PSSetShader( shader, nullptr, 0 );
	ID3D11SamplerState* const samplers[ 2 ]{ g_linear, g_point };
	context->PSSetSamplers( 0, 2, samplers );
	context->PSSetConstantBuffers( 0, 1, &g_constants );
	context->RSSetState( g_raster );
	context->RSSetViewports( 1, &viewport );
	context->OMSetDepthStencilState( g_no_depth, 0 );
	context->OMSetBlendState( g_blend[ static_cast< int >( blend ) ], factor, 0xffffffff );
	context->OMSetRenderTargets( 1, &target, nullptr );

	UINT slot = 0;
	for ( ID3D11ShaderResourceView* srv : srvs )
		if ( slot < k_srv_slots )
			context->PSSetShaderResources( slot++, 1, &srv );

	context->Draw( 3, 0 );

	context->PSSetShaderResources( 0, k_srv_slots, none );
}

void n_fx::mark_in_game( )
{
	g_last_view = ticks( );
}

bool n_fx::in_game( )
{
	const long long last = g_last_view.load( );
	return last && tick_seconds( ticks( ) - last ) < 0.5;
}

void n_fx::release( )
{
	for ( int i = 0; i < 300 && g_compiling > 0; ++i )
		std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );

	{
		std::lock_guard lock( g_shader_lock );
		for ( auto& [ body, entry ] : g_shaders ) {
			safe_release( entry->m_shader );
			if ( entry->m_state == 1 )
				safe_release( entry->m_blob );
		}
		g_shaders.clear( );
	}

	for ( auto& slot : g_gpu ) {
		safe_release( slot.m_disjoint );
		for ( auto& stamp : slot.m_stamp )
			safe_release( stamp );
		slot = { };
	}

	g_copy.release( );
	g_resolved.release( );
	release_common( );
	safe_release( g_context );
	safe_release( g_device );
}
