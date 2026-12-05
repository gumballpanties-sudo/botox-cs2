#pragma once
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <d3d11.h>

#include <atomic>
#include <initializer_list>
#include <mutex>
#include <string>

/* d3d11 screen pass plumbing. every call below: render thread, under n_fx::g_lock, n_fx::g_dead false */
namespace n_fx
{
	inline std::mutex g_lock{ };
	inline bool g_dead = false;

	/* t0..t7 = prelude Texture2D s0..s7, t8 / t9 free for typed views ( Texture2DMS ) a pass declares itself */
	inline constexpr UINT k_srv_slots = 10;

	struct frame_t {
		ID3D11Device* m_device         = nullptr;
		ID3D11DeviceContext* m_context = nullptr;
		ID3D11RenderTargetView* m_rtv  = nullptr;
		ID3D11Texture2D* m_back        = nullptr;
		UINT m_width = 0, m_height = 0;
		float m_delta = 0.f;
		/* false = recorded into the game's command list before the panorama hud ( n_hud_point ) */
		bool m_present = true;
	};

	struct target_t {
		ID3D11Texture2D* m_texture    = nullptr;
		ID3D11RenderTargetView* m_rtv = nullptr;
		ID3D11ShaderResourceView* m_srv = nullptr;
		UINT m_width = 0, m_height = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;

		bool ensure( ID3D11Device* device, UINT width, UINT height, DXGI_FORMAT format );
		void release( );
	};

	/* full d3d11 pipeline snapshot: the game's renderer caches its bindings, so every pass puts all of it back */
	struct state_guard_t {
		explicit state_guard_t( ID3D11DeviceContext* context );
		~state_guard_t( );

		state_guard_t( const state_guard_t& )            = delete;
		state_guard_t& operator=( const state_guard_t& ) = delete;

	private:
		ID3D11DeviceContext* m_context;
		ID3D11RenderTargetView* m_rtvs[ D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ]{ };
		ID3D11DepthStencilView* m_dsv = nullptr;
		ID3D11BlendState* m_blend     = nullptr;
		float m_blend_factor[ 4 ]{ };
		UINT m_sample_mask           = 0;
		ID3D11DepthStencilState* m_depth = nullptr;
		UINT m_stencil_ref               = 0;
		ID3D11RasterizerState* m_raster  = nullptr;
		UINT m_viewport_count = 0, m_scissor_count = 0;
		D3D11_VIEWPORT m_viewports[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{ };
		D3D11_RECT m_scissors[ D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE ]{ };
		ID3D11VertexShader* m_vs   = nullptr;
		ID3D11PixelShader* m_ps    = nullptr;
		ID3D11GeometryShader* m_gs = nullptr;
		ID3D11HullShader* m_hs     = nullptr;
		ID3D11DomainShader* m_ds   = nullptr;
		ID3D11Buffer* m_ps_cb      = nullptr;
		ID3D11ShaderResourceView* m_ps_srv[ k_srv_slots ]{ };
		ID3D11SamplerState* m_ps_sampler[ 2 ]{ };
		ID3D11InputLayout* m_layout = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY m_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		ID3D11Buffer* m_vb = nullptr;
		UINT m_vb_stride = 0, m_vb_offset = 0;
		ID3D11Buffer* m_ib = nullptr;
		DXGI_FORMAT m_ib_format = DXGI_FORMAT_UNKNOWN;
		UINT m_ib_offset        = 0;
	};

	/* device from the imgui font view ( Renderer keeps its own private ). false = no device yet */
	bool acquire( );
	ID3D11Device* device( );
	ID3D11DeviceContext* context( );

	/* bound rtv = back buffer ( Renderer::Render binds it ). false = nothing usable this frame */
	bool begin_frame( frame_t& frame );
	/* game's own context + back buffer view ( hud point, any thread ): passes record into that context */
	bool begin_frame( frame_t& frame, ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv );
	void end_frame( frame_t& frame );

	/* context every draw / grab below records into: the frame's, immediate outside a frame */
	ID3D11DeviceContext* pass_context( );

	/* gpu ms per effect: mark( name ) closes the zone opened by the previous mark ( or frame begin ).
	   disjoint query lives on the immediate context, present( ) brackets frames + logs averages every 5 s */
	void gpu_mark( const char* name );
	void gpu_present( );

	/* LoadLibrary d3dcompiler_47 D3DCompile, nullptr = missing */
	using compile_fn = HRESULT( WINAPI* )( LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob** );
	compile_fn compiler( );

	/* back buffer -> shared copy, re-grabbed per pass ( the pass before changed it ) */
	ID3D11ShaderResourceView* grab( frame_t& frame );
	ID3D11ShaderResourceView* grab( ID3D11DeviceContext* context, ID3D11Texture2D* source, target_t& copy );

	/* async D3DCompile ( worker thread ), body gets the shared prelude. nullptr while compiling or after a failure */
	void prefetch( const std::string& body );
	ID3D11PixelShader* pixel_shader( const std::string& body );

	enum class e_blend { none, add_src_alpha, alpha };

	/* fullscreen triangle into target, constants = c0.. float4 rows */
	void draw( ID3D11PixelShader* shader, ID3D11RenderTargetView* target, UINT width, UINT height, std::initializer_list< ID3D11ShaderResourceView* > srvs,
	           const float* constants, UINT rows, e_blend blend = e_blend::none );

	/* every screen pass in order ( screen.cpp ), one shared frame copy. caller holds g_lock + a state_guard_t */
	void run_chain( frame_t& frame );

	/* game thread: override view seen recently = a live map */
	void mark_in_game( );
	bool in_game( );

	/* render thread writes, game thread reads */
	inline std::atomic< float > g_aspect{ 16.f / 9.f };

	void release( );
}

namespace n_color_correction
{
	void preload( );
	void run( n_fx::frame_t& frame );
	void release( );
}

namespace n_bloom
{
	void preload( );
	void run( n_fx::frame_t& frame );
	void release( );
}

/* hud_point.cpp */
namespace n_hud_point
{
	void setup( );
	void shutdown( );
	/* render thread, every Present, lock held */
	void on_present( n_fx::frame_t* frame );
	/* chain already recorded before the hud this frame: Present must not run it again */
	bool ran( );
	/* our own d3d calls on this thread from now: context hooks pass them through */
	void own_calls( bool on );
	/* game thread, after the original OverrideView */
	void on_override_view( const float origin[ 3 ] );
}

namespace n_screen_blur
{
	void preload( );
	void release( );
}
