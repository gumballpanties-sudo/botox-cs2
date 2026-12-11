#include "../hooks.h"

#include "../../renderer/drawing.h"
#include "../../lua/lua.h"
#include "../../utils/perf.h"

// engine2 RenderService::OnClientOutput (game thread, once per frame)
void __fastcall OnClientOutput::hkOnClientOutput(__int64 a1, __int64 a2)
{
	{
		PERF_SCOPE("HOOK OnClientOutput paint ( ours, game thread )");
		{
			PERF_SCOPE("lua on_paint");
			g_lua.on_paint();
		}

		if (Renderer::m_bInitialized)
		{
			RenderStackSystem::ClearDrawData();
			Features::OnPaint();
			RenderStackSystem::SwapDrawData();
		}
	}

	oOnClientOutput(a1, a2);
}

// engine2 0x180062ee0: per-frame wrapper that calls ClientSidePredict(this, client_command_tick); grabs CNetworkGameClient
void __fastcall NetworkGameClientWrapper::hkNetworkGameClientWrapper(__int64 a1)
{
	NetworkGameClientWrapper::pNetworkGameClientWrapper = (void*)a1;

	oNetworkGameClientWrapper(a1);
}
