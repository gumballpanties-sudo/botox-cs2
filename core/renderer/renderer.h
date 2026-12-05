#pragma once
#include "../../core/utils/utils.h"

#include "../../ext/imgui/imgui.h"
#include "../../ext/imgui/imgui_impl_win32.h"
#include "../../ext/imgui/imgui_impl_dx11.h"
#include "../../ext/imgui/imgui_freetype.h"

#include <d3d11.h>
#include <dxgi.h>
#pragma comment( lib, "d3d11.lib" )
#pragma comment( lib, "dxgi.lib" )

#include "render.h"
#include "drawing.h"

class WindowProcedure {
public:
	static inline WNDPROC gWndProc;
	static LRESULT CALLBACK hWindowProcedure( HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam );
};

class Renderer {
public:
	static bool Setup( IDXGISwapChain* pSwapChain );
	static void Destroy( );
	static void ClearRenderTarget( );
	static void CreateRenderTarget( IDXGISwapChain* pSwapChain );
	/* Present: backbuffer bound, botox frame ( fonts, NewFrame, game draw data, menu, fade split, render ) */
	static void Render( );

	static inline bool m_bInitialized = false;
	static inline HWND hWnd           = nullptr;

private:
	static inline IDXGISwapChain* pSwapChainGlobal;
	static inline ID3D11Device* pDevice;
	static inline ID3D11DeviceContext* pContext;
	static inline ID3D11RenderTargetView* pRenderTargetView;
};
