#include "../hooks.h"
#include "../../features/prediction/run_command_trial.h"
#include "../../features/prediction/prediction.h"
#include "../../menu/menu_deps.h"

// A landing inside a movement trial makes no sound, no punch and no mark (solace's hook 0x18055bd70).
void __fastcall CheckFallingHook::hkCheckFalling(void* pServices, void* pMoveData, void* a3, void* a4)
{
	const bool trial = RunCommandTrial::Running();
	++Prediction::FallingCalls[trial ? 1 : 0];
	if (!g_ctx.m_unloading && trial && !Prediction::TrialFalling)
		return;

	oCheckFalling(pServices, pMoveData, a3, a4);
}
