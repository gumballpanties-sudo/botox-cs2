#include "hooks.h"
#include "../features/prediction/cpu_match.h"

#include <d3d11.h>
#include <atomic>
#include <cmath>

namespace {

/*
 * Steam's gameoverlayRenderer64.dll changes every update and the old signatures
 * for Present/CreateSwapChain no longer match. Grab both from the vtable of a
 * throwaway D3D11 swap chain instead (same approach as euphoria's addresses).
 */
bool acquire_swapchain_functions( void** present, void** resize_buffers )
{
    constexpr std::size_t present_index        = 8;
    constexpr std::size_t resize_buffers_index = 13;

    WNDCLASSEXA window_class{};
    window_class.cbSize        = sizeof( window_class );
    window_class.lpfnWndProc   = DefWindowProcA;
    window_class.hInstance     = GetModuleHandleA( nullptr );
    window_class.lpszClassName = "botox_dxgi_probe";

    if ( !RegisterClassExA( &window_class ) )
    {
        MESSAGE_ERROR( "failed to register dummy D3D11 window (%lu)", GetLastError() );
        return false;
    }

    const HWND window = CreateWindowExA( 0, window_class.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr,
        nullptr, window_class.hInstance, nullptr );

    if ( !window )
    {
        MESSAGE_ERROR( "failed to create dummy D3D11 window (%lu)", GetLastError() );
        UnregisterClassA( window_class.lpszClassName, window_class.hInstance );
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount       = 1;
    desc.BufferDesc.Width  = 64;
    desc.BufferDesc.Height = 64;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow      = window;
    desc.SampleDesc.Count  = 1;
    desc.Windowed          = TRUE;
    desc.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL feature_levels[]{
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0
    };

    IDXGISwapChain* swap_chain{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};

    const HRESULT result = D3D11CreateDeviceAndSwapChain( nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, feature_levels, 2,
        D3D11_SDK_VERSION, &desc, &swap_chain, &device, nullptr, &context );

    bool ok = false;

    if ( SUCCEEDED( result ) && swap_chain )
    {
        void** vtable = *reinterpret_cast< void*** >( swap_chain );
        *present        = vtable[ present_index ];
        *resize_buffers = vtable[ resize_buffers_index ];
        ok              = *present && *resize_buffers;
    }
    else
    {
        MESSAGE_ERROR( "failed to create dummy D3D11 swap chain (0x%08lX)", static_cast< unsigned long >( result ) );
    }

    if ( context )
        context->Release();
    if ( device )
        device->Release();
    if ( swap_chain )
        swap_chain->Release();

    DestroyWindow( window );
    UnregisterClassA( window_class.lpszClassName, window_class.hInstance );
    return ok;
}

bool create_hook_at( const char* name, void* address, void** original, void* detour )
{
    if ( !address )
    {
        MESSAGE_ERROR( "failed to find pattern for: %s", name );
        return false;
    }

    if ( MH_CreateHook( address, detour, original ) != MH_OK )
    {
        MESSAGE_ERROR( "failed to create hook for: %s", name );
        return false;
    }

    if ( MH_EnableHook( address ) != MH_OK )
    {
        MESSAGE_ERROR( "failed to enable hook for: %s", name );
        return false;
    }

    MESSAGE_INFO( "successfully hooked: %s", name );
    return true;
}

// Online servers are Linux: their tier0 V_sinf / V_cosf / V_sincosf jump to glibc (correctly rounded in practice), ours are the MSVC
// CRT, 1 ulp off on 0.26% of angles (AngleVectors -> wish direction). Round once from double here so prediction and trials match.
using SinFn = float( __cdecl* )( float );
using SinCosFn = void( __cdecl* )( float, float*, float* );
SinFn o_sinf{}, o_cosf{};
SinCosFn o_sincosf{};
std::atomic< uint64_t > g_math_calls{}, g_math_changed{};
std::atomic< uint64_t > g_math_logged{};

void count_math( bool changed )
{
    g_math_calls.fetch_add( 1, std::memory_order_relaxed );
    if ( changed )
        g_math_changed.fetch_add( 1, std::memory_order_relaxed );
    const uint64_t now = GetTickCount64();
    uint64_t last = g_math_logged.load( std::memory_order_relaxed );
    if ( now - last > 30000 && g_math_logged.compare_exchange_strong( last, now ) )
        MESSAGE_INFO( "[math] tier0 sin/cos rounded like glibc: %llu calls, %llu differ from the CRT result", static_cast< unsigned long long >( g_math_calls.load() ),
            static_cast< unsigned long long >( g_math_changed.load() ) );
}

float __cdecl hk_sinf( float x )
{
    const float r = static_cast< float >( std::sin( static_cast< double >( x ) ) );
    count_math( r != o_sinf( x ) );
    return r;
}

float __cdecl hk_cosf( float x )
{
    const float r = static_cast< float >( std::cos( static_cast< double >( x ) ) );
    count_math( r != o_cosf( x ) );
    return r;
}

void __cdecl hk_sincosf( float x, float* s, float* c )
{
    float os, oc;
    o_sincosf( x, &os, &oc );
    *s = static_cast< float >( std::sin( static_cast< double >( x ) ) );
    *c = static_cast< float >( std::cos( static_cast< double >( x ) ) );
    count_math( *s != os || *c != oc );
}

} // namespace

bool HooksManager::Setup()
{
    if (MH_Initialize() != MH_OK) {
        MESSAGE_ERROR("failed to initialize minhook");
        return false;
    }
    
    Interfaces::pConVar->Setup();

    void* present_address{};
    void* resize_buffers_address{};

    if ( acquire_swapchain_functions( &present_address, &resize_buffers_address ) )
    {
        create_hook_at( "PresentScene", present_address, reinterpret_cast< void** >( &PresentScene::oPresentScene ),
            reinterpret_cast< void* >( PresentScene::hkPresentScene ) );
        create_hook_at( "ResizeBuffers", resize_buffers_address, reinterpret_cast< void** >( &ResizeBuffers::oResizeBuffers ),
            reinterpret_cast< void* >( ResizeBuffers::hkResizeBuffers ) );
    }
    CreateHook("OnClientOutput", "engine2.dll", "4C 8B DC 49 89 5B ? 49 89 6B ? 49 89 73 ? 57 41 56 41 57 48 83 EC", false, &OnClientOutput::oOnClientOutput, OnClientOutput::hkOnClientOutput);
    CreateHook("RelativeMouseMode", "inputsystem.dll", "48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 0F B6 F2", false, &RelativeMouseMode::oSetRelativeMouseMode, RelativeMouseMode::hkSetRelativeMouseMode);
    CreateHook("MouseInput", "client.dll", "40 53 48 83 EC 20 80 B9 BC 0B 00 00 00 48 8B D9 0F 85 81 00 00 00 48 8B 0D", false, &MouseInput::oMouseInput, MouseInput::hkMouseInput);
    CreateHook("AddEntity", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 81", false, &AddEntity::oAddEntity, AddEntity::hkAddEntity);
    CreateHook("RemoveEntity", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 89", false, &RemoveEntity::oRemoveEntity, RemoveEntity::hkRemoveEntity);
    CreateHook("CreateMove", "client.dll", "85 D2 0F 85 ? ? ? ? 48 8B C4 44 88 40", false, &CreateMove::oCreateMove, CreateMove::hkCreateMove);
	CreateHook("NetworkGameClientWrapper", "engine2.dll", "40 53 48 83 EC ? 48 8B D9 48 8B 0D ? ? ? ? 48 8B 01 FF 50", false, &NetworkGameClientWrapper::oNetworkGameClientWrapper, NetworkGameClientWrapper::hkNetworkGameClientWrapper);
	CreateHook("ValidateUserCommand", "client.dll", "85 D2 0F 85 ? ? ? ? 48 89 5C 24 ? 56", false, &ValidateUserCommand::oValidateUserCommand, ValidateUserCommand::hkValidateUserCommand);
	CreateHook("FrameStageNotify", "client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89 ? ? ? ? 8B DA", false, &FrameStageNotify::oFrameStageNotify, FrameStageNotify::hkFrameStageNotify);
	CreateHook("OverrideView", "client.dll", "40 53 57 48 83 EC ? 48 8B FA E8 ? ? ? ? 48 8B 05 ? ? ? ? 80 78 58 00 0F 84", false, &OverrideView::oOverrideView, OverrideView::hkOverrideView);
	CreateHook("LevelInit", "client.dll", "48 89 74 24 ? 57 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B FA", false, &LevelInit::oLevelInit, LevelInit::hkLevelInit);
	CreateHook("LevelShutdown", "client.dll", "48 83 EC ? 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? 45 33 C9 45 33 C0 48 8B 01 FF 50 ? 48 85 C0 74 ? 48 8B 0D ? ? ? ? 48 8B D0 4C 8B 01 41 FF 50 ? 48 83 C4 ? E9", false, &LevelShutdown::oLevelShutdown, LevelShutdown::hkLevelShutdown);
	// the player's air move: many of them in one movement trial (AirProbe); the landing check, silent while a trial runs
	CreateHook("AirMove", "client.dll", "48 8B C4 55 53 56 57 41 56 48 8D 68 C8 48 81 EC 10 01 00 00 0F 29 70 C8 4C 8D 05", false, &AirProbe::oAirMove, AirProbe::hkAirMove);
	// walk or air move of every movement piece: a prediction run again from the rounded snapshot keeps its exact start
	CreateHook("WalkOrAir", "client.dll", "48 89 5C 24 08 57 48 83 EC 20 48 8B FA 48 8B D9 45 84 C0 75 0D E8 ? ? ? ? 84 C0 0F 84 ? ? ? ? 48 8B D7", false, &Prediction::oWalkOrAir, Prediction::hkWalkOrAir);
	CreateHook("CheckFalling", "client.dll", "40 55 57 48 81 EC C8 01 00 00 48 83 79 38 00 48 8B EA 48 8B", false, &CheckFallingHook::oCheckFalling, CheckFallingHook::hkCheckFalling);
	CreateHook("FireEventClientSide", "client.dll", "40 53 56 41 54 48 83 EC 30 48 8B F2 48 8D 99 E0 00 00 00", false, &FireEventClientSide::oFireEventClientSide, FireEventClientSide::hkFireEventClientSide);
	CreateHook("DrawGlow", "client.dll", "40 53 48 83 EC 20 48 8B 54 24 ? 48 8D 59 30 48 8B CB", false, &DrawGlow::oDrawGlow, DrawGlow::hkDrawGlow);
	if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) )
	{
		create_hook_at( "tier0 V_sinf", reinterpret_cast< void* >( GetProcAddress( tier0, "V_sinf" ) ), reinterpret_cast< void** >( &o_sinf ), reinterpret_cast< void* >( hk_sinf ) );
		create_hook_at( "tier0 V_cosf", reinterpret_cast< void* >( GetProcAddress( tier0, "V_cosf" ) ), reinterpret_cast< void** >( &o_cosf ), reinterpret_cast< void* >( hk_cosf ) );
		create_hook_at( "tier0 V_sincosf", reinterpret_cast< void* >( GetProcAddress( tier0, "V_sincosf" ) ), reinterpret_cast< void** >( &o_sincosf ),
			reinterpret_cast< void* >( hk_sincosf ) );
	}
    CpuMatch::Setup();
    Features::Setup();
    return true;
}

void HooksManager::Destroy()
{
    Features::Shutdown();
    MESSAGE_INFO("[eject] cache cleanup");
    Cache::Cleanup();
    RenderStackSystem::Clear();

    MESSAGE_INFO("[eject] unhook");
    MH_DisableHook(MH_ALL_HOOKS);
    MH_RemoveHook(MH_ALL_HOOKS);
    MH_Uninitialize();

    MESSAGE_INFO("[eject] renderer destroy");
    Renderer::Destroy();
    MESSAGE_INFO("[eject] hooks destroy done");
}
