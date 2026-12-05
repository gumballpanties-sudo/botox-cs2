// dear imgui: Renderer Backend for DirectX11, 1.89 WIP api (botox fork)
#pragma once
#include "imgui.h"

struct ID3D11Device;
struct ID3D11DeviceContext;

IMGUI_IMPL_API bool ImGui_ImplDX11_Init( ID3D11Device* device, ID3D11DeviceContext* device_context );
IMGUI_IMPL_API void ImGui_ImplDX11_Shutdown( );
IMGUI_IMPL_API void ImGui_ImplDX11_NewFrame( );
IMGUI_IMPL_API void ImGui_ImplDX11_RenderDrawData( ImDrawData* draw_data );
// botox: draw_data through an offscreen layer, composited once at alpha ( uniform fade )
IMGUI_IMPL_API void ImGui_ImplDX11_RenderDrawDataFaded( ImDrawData* draw_data, float alpha );
// botox: drops the font texture, next NewFrame uploads io.Fonts again ( atlas swap )
IMGUI_IMPL_API void ImGui_ImplDX11_DestroyFontsTexture( );
// botox: bumped on every font texture swap or release; a draw list kept across frames is stale once it moves
IMGUI_IMPL_API unsigned int ImGui_ImplDX11_FontTextureGeneration( );

IMGUI_IMPL_API void ImGui_ImplDX11_InvalidateDeviceObjects( );
IMGUI_IMPL_API bool ImGui_ImplDX11_CreateDeviceObjects( );
