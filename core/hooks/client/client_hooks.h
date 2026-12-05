#pragma once

#include "../../../valve/structs/c_view_setup.h"

#include <atomic>

// CSource2Client vtable[36]
class FrameStageNotify {
public:
	typedef void(__fastcall* fn)(void*, int);
	static inline fn oFrameStageNotify = nullptr;
	static void __fastcall hkFrameStageNotify(void* pClient, int stage);
};

// ClientModeCSNormal vtable[16]
class OverrideView {
public:
	typedef void(__fastcall* fn)(void*, CViewSetup*);
	static inline fn oOverrideView = nullptr;
	static void __fastcall hkOverrideView(void* pClientMode, CViewSetup* pSetup);
};

// ClientModeShared vtable[24] / [25] (CSNormal overrides call these first)
class LevelInit {
public:
	typedef void(__fastcall* fn)(void*, const char*);
	static inline fn oLevelInit = nullptr;
	static void __fastcall hkLevelInit(void* pClientMode, const char* szMap);
};

class LevelShutdown {
public:
	typedef void(__fastcall* fn)(void*);
	static inline fn oLevelShutdown = nullptr;
	static void __fastcall hkLevelShutdown(void* pClientMode);
};

// CGlowProperty getter the glow pass calls per entity ( rcx = CGlowProperty, returns m_iGlowType ); Andromeda Hook_DrawGlow
class DrawGlow {
public:
	typedef void*(__fastcall* fn)(void*);
	static inline fn oDrawGlow = nullptr;
	static void* __fastcall hkDrawGlow(void* pGlowProperty);
};

// CGameEventManager vtable[8]
class FireEventClientSide {
public:
	typedef bool(__fastcall* fn)(void*, void*);
	static inline fn oFireEventClientSide = nullptr;
	// the live CGameEventManager ( first arg of every event ); re-scanning the hooked prologue never matches
	static inline std::atomic<void*> pManager{ nullptr };
	static bool __fastcall hkFireEventClientSide(void* pManager, void* pEvent);
};
