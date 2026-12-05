#include "fx.h"

#include "../../hooks/hooks.h"
#include "../../menu/menu_deps.h"
#include "../../utils/utils.h"

#include "../../../ext/minhook/minhook.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

/* hud point: screen chain recorded into the game's list right before panorama binds the back buffer, so passes sit under the hud.
   d3d11 ID3D11DeviceContext slots ( Windows SDK 10.0.22621 d3d11.h ID3D11DeviceContextVtbl order ) */
namespace
{
	constexpr int k_slot_om_set_render_targets   = 33;
	constexpr int k_slot_om_set_targets_and_uavs = 34;

	using om_set_render_targets_fn = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView* );
	using om_set_targets_uavs_fn   = void( STDMETHODCALLTYPE* )( ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                                               ID3D11UnorderedAccessView* const*, const UINT* );

	/* immediate + deferred contexts can carry different method bodies: one original per hooked address */
	template< class fn_t >
	struct hook_set_t {
		void* m_target[ 2 ]{ };
		fn_t m_original[ 2 ]{ };

		fn_t original( ID3D11DeviceContext* context, const int slot ) const
		{
			void* const fn = ( *reinterpret_cast< void*** >( context ) )[ slot ];
			return fn == this->m_target[ 1 ] && this->m_original[ 1 ] ? this->m_original[ 1 ] : this->m_original[ 0 ];
		}
	};

	hook_set_t< om_set_render_targets_fn > g_om_set_render_targets{ };
	hook_set_t< om_set_targets_uavs_fn > g_om_set_targets_uavs{ };

	std::atomic< bool > g_d3d_hooked{ false };
	bool g_d3d_hook_failed = false;

	/* engine2 CPanoramaProceduralLayer vtable[ 0 ] ( 0x18013fde0 ): one per panorama window, forwards to the window renderer */
	using panorama_layer_fn = void( __fastcall* )( void*, void*, void*, void* );
	panorama_layer_fn g_panorama_layer_original = nullptr;

	/* client GetMatricesForView ( Andromeda base hook ): one accepted call = one main view rendered */
	using matrices_fn = void( __fastcall* )( void*, void*, float*, float*, float*, float* );
	matrices_fn g_matrices_original = nullptr;

	std::atomic< DWORD > g_own_thread{ 0 };

	constexpr int k_panorama_threads = 8;
	std::atomic< DWORD > g_panorama_thread[ k_panorama_threads ]{ };
	std::atomic< int > g_panorama_calls{ 0 };

	bool on_panorama_thread( )
	{
		const DWORD id = GetCurrentThreadId( );
		for ( auto& slot : g_panorama_thread )
			if ( slot.load( std::memory_order_relaxed ) == id )
				return true;
		return false;
	}

	ID3D11Resource* resource_of( ID3D11View* view )
	{
		if ( !view )
			return nullptr;
		ID3D11Resource* resource = nullptr;
		view->GetResource( &resource );
		if ( resource )
			resource->Release( ); /* bound / being bound: alive for this call */
		return resource;
	}

	std::atomic< ID3D11Resource* > g_back{ nullptr };
	std::atomic< int > g_present_gen{ 0 };
	std::atomic< int > g_matrix_accepted{ 0 };
	std::atomic< int > g_view_gen{ 0 };
	std::atomic< int > g_hud_view_gen{ -1 };
	std::atomic< int > g_hud_present_gen{ -100 };
	std::atomic< int > g_hud_runs{ 0 };
	std::atomic< int > g_panorama_back_binds{ 0 };
	bool g_hud_blocked_logged = false;

	std::mutex g_view_lock{ };
	float g_override_origin[ 3 ]{ };
	bool g_have_override = false;

	void run_hud_chain( ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv )
	{
		std::lock_guard lock( n_fx::g_lock );
		if ( n_fx::g_dead || !n_fx::in_game( ) || !n_fx::acquire( ) )
			return;

		g_own_thread = GetCurrentThreadId( );
		{
			const n_fx::state_guard_t guard( context );
			n_fx::frame_t frame{ };
			if ( n_fx::begin_frame( frame, context, rtv ) ) {
				n_fx::run_chain( frame );
				n_fx::end_frame( frame );
			}
		}
		g_own_thread = 0;

		g_hud_present_gen = g_present_gen.load( );
		if ( ++g_hud_runs == 1 )
			MESSAGE_INFO( "[f_screen] hud point live: chain recorded before panorama on ctx %p ( thread %lu )", static_cast< void* >( context ),
			              GetCurrentThreadId( ) );
	}

	void on_bind( ID3D11DeviceContext* context, const UINT count, ID3D11RenderTargetView* const* rtvs )
	{
		if ( !count || !rtvs || !rtvs[ 0 ] || !on_panorama_thread( ) )
			return;
		ID3D11Resource* const back = g_back.load( std::memory_order_relaxed );
		if ( !back || resource_of( rtvs[ 0 ] ) != back )
			return;
		++g_panorama_back_binds;
		const int view_gen = g_matrix_accepted.load( ) ? g_view_gen.load( ) : g_present_gen.load( );
		int expected       = g_hud_view_gen.load( );
		if ( expected != view_gen && g_hud_view_gen.compare_exchange_strong( expected, view_gen ) )
			run_hud_chain( context, rtvs[ 0 ] );
	}

	void STDMETHODCALLTYPE hk_om_set_render_targets( ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv )
	{
		const auto original = g_om_set_render_targets.original( context, k_slot_om_set_render_targets );
		if ( !g_ctx.m_unloading && g_own_thread.load( std::memory_order_relaxed ) != GetCurrentThreadId( ) )
			on_bind( context, count, rtvs );
		original( context, count, rtvs, dsv );
	}

	void STDMETHODCALLTYPE hk_om_set_targets_uavs( ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv,
	                                               UINT uav_start, UINT uav_count, ID3D11UnorderedAccessView* const* uavs, const UINT* initial )
	{
		const auto original = g_om_set_targets_uavs.original( context, k_slot_om_set_targets_and_uavs );
		/* D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL: uav only update */
		if ( !g_ctx.m_unloading && count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL &&
		     g_own_thread.load( std::memory_order_relaxed ) != GetCurrentThreadId( ) )
			on_bind( context, count, rtvs );
		original( context, count, rtvs, dsv, uav_start, uav_count, uavs, initial );
	}

	void __fastcall hk_panorama_layer( void* layer, void* a, void* b, void* c )
	{
		if ( g_ctx.m_unloading ) {
			g_panorama_layer_original( layer, a, b, c );
			return;
		}

		const DWORD id             = GetCurrentThreadId( );
		std::atomic< DWORD >* mine = nullptr;
		for ( auto& slot : g_panorama_thread ) {
			DWORD expected = 0;
			if ( slot.compare_exchange_strong( expected, id ) ) {
				mine = &slot;
				break;
			}
		}
		++g_panorama_calls;

		g_panorama_layer_original( layer, a, b, c );

		if ( mine )
			*mine = 0;
	}

	void __fastcall hk_matrices( void* rcx, void* view, float* world_to_view, float* view_to_projection, float* world_to_projection, float* world_to_pixels )
	{
		g_matrices_original( rcx, view, world_to_view, view_to_projection, world_to_projection, world_to_pixels );

		if ( g_ctx.m_unloading || !world_to_view || !view_to_projection || !world_to_projection )
			return;

		float w2v[ 4 ][ 4 ], v2p[ 4 ][ 4 ];
		std::memcpy( w2v, world_to_view, sizeof( w2v ) );
		std::memcpy( v2p, view_to_projection, sizeof( v2p ) );

		/* main view only: camera = -R^T t at the OverrideView origin, perspective projection */
		float camera[ 3 ]{ };
		for ( int axis = 0; axis < 3; ++axis )
			camera[ axis ] = -( w2v[ 0 ][ axis ] * w2v[ 0 ][ 3 ] + w2v[ 1 ][ axis ] * w2v[ 1 ][ 3 ] + w2v[ 2 ][ axis ] * w2v[ 2 ][ 3 ] );

		std::lock_guard lock( g_view_lock );
		if ( g_have_override ) {
			const float dx = camera[ 0 ] - g_override_origin[ 0 ], dy = camera[ 1 ] - g_override_origin[ 1 ], dz = camera[ 2 ] - g_override_origin[ 2 ];
			if ( dx * dx + dy * dy + dz * dz > 16.f )
				return;
		}
		const bool perspective = std::fabs( v2p[ 3 ][ 2 ] ) > 1e-6f && std::fabs( v2p[ 2 ][ 3 ] ) > 1e-6f && std::fabs( v2p[ 3 ][ 3 ] ) < 1e-6f;
		if ( !perspective )
			return;

		++g_matrix_accepted;
		++g_view_gen;
	}
}

bool n_hud_point::ran( )
{
	return g_present_gen.load( ) - g_hud_present_gen.load( ) <= 1;
}

void n_hud_point::own_calls( const bool on )
{
	g_own_thread = on ? GetCurrentThreadId( ) : 0;
}

void n_hud_point::on_present( n_fx::frame_t* frame )
{
	const int gen = ++g_present_gen;

	if ( frame && frame->m_back )
		g_back = frame->m_back;

	/* lazy d3d hooks: the device exists now */
	if ( !g_d3d_hooked && !g_d3d_hook_failed && n_fx::acquire( ) && n_fx::context( ) ) {
		g_d3d_hook_failed = true;
		ID3D11DeviceContext* contexts[ 2 ]{ n_fx::context( ), nullptr };
		n_fx::device( )->CreateDeferredContext( 0, &contexts[ 1 ] );

		bool ok = true;
		for ( int set = 0; set < 2 && ok; ++set ) {
			if ( !contexts[ set ] )
				continue;
			void** const table = *reinterpret_cast< void*** >( contexts[ set ] );
			const auto hook    = [ & ]( auto& hooks, const int slot, void* detour ) {
                void* const target = table[ slot ];
                if ( set == 1 && target == hooks.m_target[ 0 ] )
                    return;
                hooks.m_target[ set ] = target;
                ok = ok && MH_CreateHook( target, detour, reinterpret_cast< void** >( &hooks.m_original[ set ] ) ) == MH_OK && MH_EnableHook( target ) == MH_OK;
			};
			hook( g_om_set_render_targets, k_slot_om_set_render_targets, reinterpret_cast< void* >( &hk_om_set_render_targets ) );
			hook( g_om_set_targets_uavs, k_slot_om_set_targets_and_uavs, reinterpret_cast< void* >( &hk_om_set_targets_uavs ) );
		}

		MESSAGE_INFO( "[f_screen] d3d11 context hooks %s ( deferred ctx %s )", ok ? "on" : "FAILED", contexts[ 1 ] ? "made" : "unavailable" );
		if ( contexts[ 1 ] )
			contexts[ 1 ]->Release( );
		g_d3d_hooked      = ok;
		g_d3d_hook_failed = !ok;
	}

	if ( gen == 900 && !g_hud_runs.load( ) && !g_hud_blocked_logged ) {
		g_hud_blocked_logged = true;
		MESSAGE_INFO( "[f_screen] hud point not reached ( panorama calls %d, back buffer binds on its thread %d ): screen passes stay at Present, over the hud",
		              g_panorama_calls.load( ), g_panorama_back_binds.load( ) );
	}
}

void n_hud_point::setup( )
{
	HooksManager::CreateHook( "f_screen PanoramaProceduralLayer render", "engine2.dll",
	                          "48 89 6C 24 ? 56 57 41 56 48 83 EC ? 48 8B F9 49 8B F1 48 8B 49 ? 49 8B E8 4C 8B F2 48 85 C9 74 ? 48 89 5C 24 ? 48 8B 5F", false,
	                          &g_panorama_layer_original, reinterpret_cast< void* >( &hk_panorama_layer ) );
	HooksManager::CreateHook( "f_screen GetMatricesForView", "client.dll", "48 8B C4 48 89 68 ? 48 89 70 ? 57 48 81 EC ? ? ? ? 0F 29 70 ? 49 8B F1", false,
	                          &g_matrices_original, reinterpret_cast< void* >( &hk_matrices ) );
}

/* f_screen::shutdown holds n_fx::g_lock around this */
void n_hud_point::shutdown( )
{
	if ( g_d3d_hooked ) {
		for ( auto* target : { g_om_set_render_targets.m_target[ 0 ], g_om_set_render_targets.m_target[ 1 ], g_om_set_targets_uavs.m_target[ 0 ],
		                       g_om_set_targets_uavs.m_target[ 1 ] } )
			if ( target )
				MH_DisableHook( target );
		g_d3d_hooked = false;
	}
	g_back = nullptr;
}

void n_hud_point::on_override_view( const float origin[ 3 ] )
{
	std::lock_guard lock( g_view_lock );
	std::memcpy( g_override_origin, origin, sizeof( g_override_origin ) );
	g_have_override = true;
}
