#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../features/movement/movement.h"
#include "../../features/aimbot/grenade_aim.h"
#include "../../features/aimbot/aimbot.h"
#include <chrono>

// CCSGOInput vtable[5]; the cmd is final once the original returns (buttons already copied into the pb)
void CreateMove::hkCreateMove(CCSGOInput* a1, int a2, char a3)
{
	oCreateMove(a1, a2, a3);
	const auto started = std::chrono::steady_clock::now();

	Globals::LocalPlayerPawn = C_CSPlayerPawn::GetLocalPlayer();
	Globals::LocalPlayerController = CCSPlayerController::GetLocalPlayer();
	if (!Globals::LocalPlayerPawn || !Globals::LocalPlayerController)
		return;

	if (Globals::LocalPlayerPawn->IsEntityAlive() && Globals::LocalPlayerPawn->GetWeaponServices())
		Globals::ActiveWeapon = (C_CSWeapon*)EntitySystem::GetEntityByHandle(Globals::LocalPlayerPawn->GetWeaponServices()->GetWeaponHandle());

	CUserCmd* pUserCmd = CUserCmd::GetUserCmd(Globals::LocalPlayerController);
	if (!pUserCmd || !pUserCmd->Base())
		return;

	g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, true);

	Features::OnCreateMove(pUserCmd);

	// phase 3 movement features go here; they edit pUserCmd (SetButton / SetMove / AddSubtickButton) before the predict below

	// after every module's movement edit: the trial tick sees the cmd as it goes out
	n_nospread::solve(pUserCmd);

	Prediction::Run(pUserCmd);
	// after the predict: post-move eye for the throw, and the last view writer before the cmd goes out
	n_grenade_aim::aim(pUserCmd);
	Prediction::NetTick(pUserCmd, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());

	g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, false);

	// what the cmd carries as it goes out, after every module and lua: where the next tick starts
	Movement::NoteSent(pUserCmd);
}
