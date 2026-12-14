#include "../hooks.h"
#include "../../utils/perf.h"
#include "../../features/screen/fx.h"

HRESULT __stdcall PresentScene::hkPresentScene( IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags )
{
	{
		PERF_SCOPE( "HOOK Present ( ours, render thread )" );
		if ( !Renderer::m_bInitialized )
			Renderer::Setup( pSwapChain );

		Renderer::Render( );
	}
	perf::report( );

	return oPresentScene( pSwapChain, SyncInterval, Flags );
}

HRESULT __stdcall CreateSwapChain::hkCreateSwapChain( IDXGIFactory* pFactory, IUnknown* pDevice, DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain )
{
	Renderer::ClearRenderTarget( );

	return oCreateSwapChain( pFactory, pDevice, pDesc, ppSwapChain );
}

HRESULT __stdcall ResizeBuffers::hkResizeBuffers( IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat,
                                                  UINT SwapChainFlags )
{
	/* our view holds a backbuffer ref: ResizeBuffers fails while any is alive */
	Renderer::ClearRenderTarget( );

	HRESULT hr = oResizeBuffers( pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags );

	if ( SUCCEEDED( hr ) && Renderer::m_bInitialized )
		Renderer::CreateRenderTarget( pSwapChain );

	return hr;
}
