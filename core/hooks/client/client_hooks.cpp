#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../features/prediction/run_command_trial.h"
#include "../../features/esp/esp.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/structs/c_view_setup.h"
#include "../../utils/perf.h"

#include <cmath>

// IGameEvent vtable[1] = GetName ( verified p1 )
static const char* EventName(void* pEvent)
{
	__try
	{
		return reinterpret_cast<const char* (__fastcall*)(void*)>((*static_cast<void***>(pEvent))[1])(pEvent);
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return "";
	}
}

void __fastcall FrameStageNotify::hkFrameStageNotify(void* pClient, int stage)
{
	{
		PERF_SCOPE("HOOK FrameStageNotify ( ours )");
		{
			PERF_SCOPE("lua on_frame_stage");
			g_lua.on_frame_stage(stage);
		}
		Features::OnFrameStage(stage);
	}
	oFrameStageNotify(pClient, stage);
}

void __fastcall OverrideView::hkOverrideView(void* pClientMode, CViewSetup* pSetup)
{
	oOverrideView(pClientMode, pSetup);
	PERF_SCOPE("HOOK OverrideView ( ours )");
	if (pSetup)
		Features::OnOverrideView(pSetup);

	// debug ( eb camera jitter 12-04 ): camera z reversals in frames after a trial vs without, view setups mid-trial
	if (pSetup)
	{
		PERF_SCOPE("OverrideView [camera] debug");
		static float z1 = 0.f, z2 = 0.f;
		static uint64_t lastTrials = 0;
		static int framesTrial = 0, bobsTrial = 0, framesClean = 0, bobsClean = 0, midTrial = 0;
		static float worst = 0.f;
		static ULONGLONG lastLog = 0;
		const float z = pSetup->Origin.z;
		const uint64_t trials = RunCommandTrial::Trials();
		const bool afterTrial = trials != lastTrials;
		lastTrials = trials;
		if (RunCommandTrial::Running())
			++midTrial;
		const float d1 = z1 - z2, d2 = z - z1;
		const bool bob = (d1 > 0.25f && d2 < -0.25f) || (d1 < -0.25f && d2 > 0.25f);
		if (afterTrial)
		{
			++framesTrial;
			bobsTrial += bob;
		}
		else
		{
			++framesClean;
			bobsClean += bob;
		}
		if (bob)
			worst = (std::max)(worst, (std::min)(std::fabs(d1), std::fabs(d2)));
		// per-frame window: 90 frames from a trial frame, every 6 s
		static int window = 0;
		static ULONGLONG lastWindow = 0;
		if (!window && afterTrial && GetTickCount64() - lastWindow > 6000)
		{
			window = 90;
			lastWindow = GetTickCount64();
		}
		if (window)
		{
			--window;
			float nz[4] = {};
			uint8_t nb[3] = {};
			if (RunCommandTrial::DebugNode(Globals::LocalPlayerPawn, nz, nb))
				MESSAGE_INFO("[camera] f trial=%d bob=%d cam=%.2f eye=%.2f abs=%.2f org=%.2f wrap=%.2f rend=%.2f n4=%u n5=%u dirty=%u",
					afterTrial ? 1 : 0, bob ? 1 : 0, z, z - nz[3], nz[0], nz[1], nz[2], nz[3], nb[0], nb[1], nb[2]);
		}
		z2 = z1;
		z1 = z;
		const ULONGLONG now = GetTickCount64();
		if (now - lastLog > 3000 && (bobsTrial || bobsClean || midTrial))
		{
			lastLog = now;
			MESSAGE_INFO("[camera] z reversals: after trial %d/%d frames, clean %d/%d frames, worst %.2f u, view mid-trial %d, view thread %lu",
				bobsTrial, framesTrial, bobsClean, framesClean, worst, midTrial, GetCurrentThreadId());
			framesTrial = bobsTrial = framesClean = bobsClean = midTrial = 0;
			worst = 0.f;
		}
	}
}

void __fastcall LevelInit::hkLevelInit(void* pClientMode, const char* szMap)
{
	oLevelInit(pClientMode, szMap);
	MESSAGE_INFO("level init: %s", szMap ? szMap : "?");
	Features::OnLevelInit(szMap ? szMap : "");
	g_lua.on_level_init();
}

void __fastcall LevelShutdown::hkLevelShutdown(void* pClientMode)
{
	g_lua.on_level_shutdown();
	Features::OnLevelShutdown();
	Cache::Cleanup();
	Globals::LocalPlayerPawn = nullptr;
	Globals::LocalPlayerController = nullptr;
	Globals::ActiveWeapon = nullptr;
	oLevelShutdown(pClientMode);
}

void* __fastcall DrawGlow::hkDrawGlow(void* pGlowProperty)
{
	void* result = oDrawGlow(pGlowProperty);
	PERF_SCOPE("HOOK DrawGlow ( ours )");
	if (pGlowProperty && !g_ctx.m_unloading)
		n_esp::reapply_glow(pGlowProperty);
	return result;
}

bool __fastcall FireEventClientSide::hkFireEventClientSide(void* pManager, void* pEvent)
{
	if (pManager)
		FireEventClientSide::pManager.store(pManager, std::memory_order_relaxed);
	if (pEvent)
	{
		PERF_SCOPE("HOOK FireEventClientSide ( ours )");
		g_lua.on_event(reinterpret_cast<game_event_t*>(pEvent));
		const char* name = EventName(pEvent);
		Features::OnEvent(pEvent, name ? name : "");
	}
	return oFireEventClientSide(pManager, pEvent);
}
