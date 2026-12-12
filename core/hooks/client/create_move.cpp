#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/structs/structs.h"
#include "../../features/movement/movement.h"
#include "../../features/aimbot/grenade_aim.h"
#include "../../features/esp/vp_grenade.h"
#include "../../features/aimbot/aimbot.h"
#include "../../utils/perf.h"
#include <chrono>

namespace n_practice
{
	void rec_begin_cmd(CUserCmd* cmd);
}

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
	// v1 engine prediction, before the game's CreateMove: online the client leaves every command since the last server
	// snapshot unpredicted (at 250 ms ~32 of them) and each trial start below would replay them through RunCommand. This
	// runs the engine's own ClientSidePredict on the command the last pass left, so the pawn the new command is planned
	// from is where it ended. Once per tick (CreateMove goes over it 2-4 times).
	{
		Globals::LocalPlayerPawn = C_CSPlayerPawn::GetLocalPlayer();
		Globals::LocalPlayerController = CCSPlayerController::GetLocalPlayer();
		if (Globals::LocalPlayerController)
			Prediction::RunBeforeCreateMove(CUserCmd::GetUserCmd(Globals::LocalPlayerController));
	}

	oCreateMove(a1, a2, a3);
	PERF_SCOPE("HOOK CreateMove ( ours )");
	const auto started = std::chrono::steady_clock::now();

	CUserCmd* pUserCmd = nullptr;
	{
		PERF_SCOPE("cm locals + GetUserCmd");
		Globals::LocalPlayerPawn = C_CSPlayerPawn::GetLocalPlayer();
		Globals::LocalPlayerController = CCSPlayerController::GetLocalPlayer();
		if (!Globals::LocalPlayerPawn || !Globals::LocalPlayerController)
			return;

		if (Globals::LocalPlayerPawn->IsEntityAlive() && Globals::LocalPlayerPawn->GetWeaponServices())
			Globals::ActiveWeapon = (C_CSWeapon*)EntitySystem::GetEntityByHandle(Globals::LocalPlayerPawn->GetWeaponServices()->GetWeaponHandle());

		pUserCmd = CUserCmd::GetUserCmd(Globals::LocalPlayerController);
		if (!pUserCmd || !pUserCmd->Base())
			return;
	}

	{
		PERF_SCOPE("cm Prediction::RestoreBeforeMove");
		Prediction::RestoreBeforeMove(pUserCmd);
	}

	// before anything reads the cmd: your input snapshot, a playing route's frame goes on
	{
		PERF_SCOPE("cm rec_begin_cmd");
		n_practice::rec_begin_cmd(pUserCmd);
	}

	{
		PERF_SCOPE("lua on_create_move pre");
		g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, true);
	}

	Features::OnCreateMove(pUserCmd);

	// phase 3 movement features go here; they edit pUserCmd (SetButton / SetMove / AddSubtickButton) before the predict below

	{
		PERF_SCOPE("cm grenade pre");
		n_vp_grenade::on_create_move_pre(pUserCmd);
	}
	{
		PERF_SCOPE("cm Prediction::Run ( 1 tick trial )");
		Prediction::Run(pUserCmd);
	}
	FixCmdButtons(pUserCmd, true);
	// after the predict: post-move eye for the throw, and the last view writer before the cmd goes out
	{
		PERF_SCOPE("cm grenade post + aim");
		n_vp_grenade::on_create_move_post(pUserCmd);
		n_grenade_aim::aim(pUserCmd);
	}
	{
		PERF_SCOPE("cm Prediction::NetTick");
		Prediction::NetTick(pUserCmd, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
	}

	{
		PERF_SCOPE("lua on_create_move post");
		g_lua.on_create_move(reinterpret_cast<c_user_cmd*>(pUserCmd), nullptr, false);
	}

	// what the cmd carries as it goes out, after every module and lua: where the next tick starts
	{
		PERF_SCOPE("cm NoteSent");
		Movement::NoteSent(pUserCmd);
	}
	{
		PERF_SCOPE("cm TickCompareSent ( tickdiag )");
		Prediction::TickCompareSent(pUserCmd);
	}

}
