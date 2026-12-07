#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/structs/structs.h"
#include "../../features/movement/movement.h"

namespace {
void FixCmdButtons(CUserCmd* pCmd, bool shouldCorrect)
{
	if (!pCmd || !pCmd->Base() || !Prediction::Pre.Valid || !Prediction::Post.Valid)
		return;

	if (!(Prediction::Post.Flags & FL_ONGROUND) && !(Prediction::Pre.Flags & FL_ONGROUND) && shouldCorrect)
		return;

	CBaseUserCmdPB* pBase = pCmd->Base();
	if (pBase->ForwardMove > 0.0f)
	{
		pCmd->ButtonState.Value |= IN_FORWARD;
		pCmd->ButtonState.ValueChanged &= ~IN_FORWARD;
		pCmd->ButtonState.ValueScroll &= ~IN_FORWARD;
	}
	else if (pBase->ForwardMove < 0.0f)
	{
		pCmd->ButtonState.Value |= IN_BACK;
		pCmd->ButtonState.ValueChanged &= ~IN_BACK;
		pCmd->ButtonState.ValueScroll &= ~IN_BACK;
	}

	// CS2 CBaseUserCmdPB::SideMove (+0x5C, protobuf leftmove): + is IN_MOVELEFT, - is IN_MOVERIGHT
	if (pBase->SideMove > 0.0f)
	{
		pCmd->ButtonState.Value |= IN_MOVELEFT;
		pCmd->ButtonState.ValueChanged &= ~IN_MOVELEFT;
		pCmd->ButtonState.ValueScroll &= ~IN_MOVELEFT;
	}
	else if (pBase->SideMove < 0.0f)
	{
		pCmd->ButtonState.Value |= IN_MOVERIGHT;
		pCmd->ButtonState.ValueChanged &= ~IN_MOVERIGHT;
		pCmd->ButtonState.ValueScroll &= ~IN_MOVERIGHT;
	}

	pCmd->SyncButtonsPB();
}
} // namespace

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

	Prediction::RestoreBeforeMove(pUserCmd);

	g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, true);

	Features::OnCreateMove(pUserCmd);

	// phase 3 movement features go here; they edit pUserCmd (SetButton / SetMove / AddSubtickButton) before the predict below

	Prediction::Run(pUserCmd);
	FixCmdButtons(pUserCmd, true);

	g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, false);

	// what the cmd carries as it goes out, after every module and lua: where the next tick starts
	Movement::NoteSent(pUserCmd);

	Prediction::RestoreAfterMove();
}
