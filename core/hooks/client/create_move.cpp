#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../features/movement/movement.h"

// CCSGOInput vtable[5]; the cmd is final once the original returns (buttons already copied into the pb)
void CreateMove::hkCreateMove(CCSGOInput* a1, int a2, char a3)
{
	oCreateMove(a1, a2, a3);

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

	Prediction::Run(pUserCmd);

	g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, false);

	// what the cmd carries as it goes out, after every module and lua: where the next tick starts
	Movement::NoteSent(pUserCmd);
}
