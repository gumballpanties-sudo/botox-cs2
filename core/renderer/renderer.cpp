#include "renderer.h"

#include "../hooks/hooks.h"
#include "../menu/menu_deps.h"
#include "../lua/lua.h"
#include "../features/extras/web/web.h"
#include "../utils/perf.h"

bool Renderer::Setup( IDXGISwapChain* pSwapChain )
{
	if ( m_bInitialized || pDevice )
		return true;

	if ( FAILED( pSwapChain->GetDevice( __uuidof( ID3D11Device ), reinterpret_cast< void** >( &pDevice ) ) ) )
		return false;

	pSwapChainGlobal = pSwapChain;

	pDevice->GetImmediateContext( &pContext );

	DXGI_SWAP_CHAIN_DESC swapChainDesc = { };
	if ( FAILED( pSwapChainGlobal->GetDesc( &swapChainDesc ) ) )
		return false;

	/* SDL_app: the game window the swapchain presents to */
	hWnd = swapChainDesc.OutputWindow;

	g_config.on_attach( );
	g_fonts.on_attach( );

	CreateRenderTarget( pSwapChain );

	/* W proc: WM_CHAR arrives as one utf-16 unit ( botox imgui_impl_win32 ) */
	WindowProcedure::gWndProc =
		reinterpret_cast< WNDPROC >( SetWindowLongPtrW( hWnd, GWLP_WNDPROC, reinterpret_cast< LONG_PTR >( WindowProcedure::hWindowProcedure ) ) );

	MESSAGE_SUCCESS( "successfully initialized renderer" );

	return true;
}

void Renderer::Destroy( )
{
	if ( WindowProcedure::gWndProc && hWnd )
		SetWindowLongPtrW( hWnd, GWLP_WNDPROC, reinterpret_cast< LONG_PTR >( WindowProcedure::gWndProc ) );

	g_ctx.m_unloading = true;
	g_render.on_release( );

	if ( pRenderTargetView ) {
		pRenderTargetView->Release( );
		pRenderTargetView = nullptr;
	}
	if ( pContext ) {
		pContext->Release( );
		pContext = nullptr;
	}
	if ( pDevice ) {
		pDevice->Release( );
		pDevice = nullptr;
	}

	m_bInitialized = false;
}

void Renderer::ClearRenderTarget( )
{
	if ( pRenderTargetView ) {
		pRenderTargetView->Release( );
		pRenderTargetView = nullptr;
	}
}

void Renderer::CreateRenderTarget( IDXGISwapChain* pSwapChain )
{
	ClearRenderTarget( );

	ID3D11Texture2D* pBackBuffer = nullptr;
	if ( FAILED( pSwapChain->GetBuffer( 0, IID_PPV_ARGS( &pBackBuffer ) ) ) )
		return;

	D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{ };
	rtvDesc.Format             = DXGI_FORMAT_R8G8B8A8_UNORM;
	rtvDesc.ViewDimension      = D3D11_RTV_DIMENSION_TEXTURE2D;
	rtvDesc.Texture2D.MipSlice = 0;

	HRESULT hr = pDevice->CreateRenderTargetView( pBackBuffer, &rtvDesc, &pRenderTargetView );

	if ( FAILED( hr ) ) {
		rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
		hr                    = pDevice->CreateRenderTargetView( pBackBuffer, &rtvDesc, &pRenderTargetView );
		if ( FAILED( hr ) )
			pDevice->CreateRenderTargetView( pBackBuffer, nullptr, &pRenderTargetView );
	}

	pBackBuffer->Release( );
}

void Renderer::Render( )
{
	if ( !pContext )
		return;

	if ( !pRenderTargetView )
		CreateRenderTarget( pSwapChainGlobal );
	if ( !pRenderTargetView )
		return;

	pContext->OMSetRenderTargets( 1, &pRenderTargetView, nullptr );

	PERF_SCOPE( "render: imgui frame incl. everything below" );
	g_render.on_present(
		hWnd, pDevice, pContext,
		[ ]( ) {
			{
				PERF_SCOPE( "render: RenderStackSystem draw" );
				RenderStackSystem::RenderDrawData( ImGui::GetBackgroundDrawList( ) );
			}
			Features::OnRender( ImGui::GetBackgroundDrawList( ) );
			PERF_SCOPE( "lua on_render" );
			g_lua.on_render( ImGui::GetBackgroundDrawList( ) );
		},
		[ ]( ) {
			PERF_SCOPE( "render: menu / UI::Setup" );
			UI::Setup( );
		} );

	/* only once the imgui context exists: OnClientOutput ( game thread ) reads ImGui::GetFont( ) behind this flag */
	m_bInitialized = g_render.m_initialised;
}

static int released_key( const UINT uMsg, const WPARAM wParam )
{
	switch ( uMsg ) {
	case WM_KEYUP:
	case WM_SYSKEYUP: return static_cast< int >( wParam );
	case WM_MBUTTONUP: return VK_MBUTTON;
	case WM_XBUTTONUP: return GET_XBUTTON_WPARAM( wParam ) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
	default: return 0;
	}
}

LRESULT WindowProcedure::hWindowProcedure( HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam )
{
	/* read once: Destroy can restore the proc mid-message */
	const WNDPROC old_wnd_proc = gWndProc;

	const auto pass_to_game = [ & ]( ) -> LRESULT {
		return old_wnd_proc ? CallWindowProcW( old_wnd_proc, hWnd, uMsg, wParam, lParam ) : DefWindowProcW( hWnd, uMsg, wParam, lParam );
	};

	if ( g_ctx.m_unloading || !g_render.m_initialised || !ImGui::GetCurrentContext( ) )
		return pass_to_game( );

	/* botox wndproc: menu toggles on the key's release */
	if ( const int key = released_key( uMsg, wParam ); key && key == g_menu.menu_key( ) ) {
		g_menu.m_opened = !g_menu.m_opened;
		RelativeMouseMode::OnMenuToggle( g_menu.m_opened );
	}

	const bool release = released_key( uMsg, wParam ) || uMsg == WM_LBUTTONUP || uMsg == WM_RBUTTONUP;

	if ( !g_menu.m_opened ) {
		/* ups only: no key stays held in imgui across a close */
		if ( release )
			ImGui_ImplWin32_WndProcHandler( hWnd, uMsg, wParam, lParam );
		if ( Web_OnInput( uMsg, static_cast< std::uintptr_t >( wParam ) ) )
			return 0;
		return pass_to_game( );
	}

	if ( ImGui_ImplWin32_WndProcHandler( hWnd, uMsg, wParam, lParam ) )
		return TRUE;

	switch ( uMsg ) {
	/* ups still reach the game so nothing it saw go down stays held */
	case WM_KEYUP:
	case WM_SYSKEYUP:
	case WM_LBUTTONUP:
	case WM_RBUTTONUP:
	case WM_MBUTTONUP:
	case WM_XBUTTONUP: return pass_to_game( );

	case WM_MOUSEMOVE:
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONDBLCLK:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONDBLCLK:
	case WM_XBUTTONDOWN:
	case WM_XBUTTONDBLCLK:
	case WM_MOUSEWHEEL:
	case WM_MOUSEHWHEEL:
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
	case WM_CHAR:
	case WM_SYSCHAR:
	case WM_UNICHAR: return 0;

	/* raw mouse / keyboard: skip the game, DefWindowProc frees the input buffer */
	case WM_INPUT: return DefWindowProcW( hWnd, uMsg, wParam, lParam );
	}

	return pass_to_game( );
}
