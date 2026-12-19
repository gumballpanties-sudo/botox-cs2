#include "../hooks.h"

#include "../../lua/lua.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../../valve/structs/structs.h"
#include "../../features/movement/movement.h"
#include "../../features/aimbot/grenade_aim.h"
#include "../../features/esp/vp_grenade.h"
#include "../../features/aimbot/aimbot.h"
#include "../../utils/perf.h"
#include "../../features/prediction/server_sanitize.h"
#include <chrono>

namespace n_practice
{
	void rec_begin_cmd(CUserCmd* cmd);
}
void view_flip_cmd(CUserCmd* cmd);                         // view.cpp
void view_flip_features_turned(float from, float to);      // view.cpp

namespace {
// the server's cmd sanitizer on our final cmd (server_sanitize.h): what it would wrap / zero is predicted the same way here
void SanitizeLikeServer(CUserCmd* pCmd)
{
	CBaseUserCmdPB* const pBase = pCmd->CSGOUserCmd.BaseUserCmd;
	if (!pBase)
		return;
	using namespace server_sanitize;
	static uint32_t cmds = 0, angles = 0, moves = 0, whens = 0, analog = 0, turns = 0;
	static float lastFrom = 0.f, lastTo = 0.f;
	static uint32_t lastCmd = 0;
	bool any = false;
	if ((pBase->HasBits & BASE_BITS_VIEWANGLES) && pBase->ViewAngles)
	{
		const uint32_t bits = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(pBase->ViewAngles) + 0x10);
		float* const angle = &pBase->ViewAngles->Angle.x;
		for (int k = 0; k < 3; ++k)
			if ((bits & (1u << k)) && Set(angle[k], BaseAngle(angle[k])))
				any = true, ++angles;
	}
	if ((pBase->HasBits & BASE_BITS_FORWARDMOVE) && Set(pBase->ForwardMove, Limit(pBase->ForwardMove, 10.f)))
		any = true, ++moves;
	if ((pBase->HasBits & BASE_BITS_LEFTMOVE) && Set(pBase->SideMove, Limit(pBase->SideMove, 10.f)))
		any = true, ++moves;
	if ((pBase->HasBits & BASE_BITS_UPMOVE) && Set(pBase->UpMove, Limit(pBase->UpMove, 10.f)))
		any = true, ++moves;
	auto& steps = pBase->SubtickMoves;
	const int count = steps.pRep ? (steps.nCurrentSize < steps.pRep->nAllocatedSize ? steps.nCurrentSize : steps.pRep->nAllocatedSize) : 0;
	for (int i = 0; i < count; ++i)
	{
		CSubtickMoveStep* const s = steps.pRep->tElements[i];
		if (!s)
			continue;
		const uint32_t bits = s->HasBits;
		if ((bits & MOVESTEP_BITS_WHEN) && Set(s->When, Limit(s->When, 2.f)))
			any = true, ++whens;
		if ((bits & MOVESTEP_BITS_ANALOG_FORWARD_DELTA) && Set(s->AnalogForwardDelta, Limit(s->AnalogForwardDelta, 10.f)))
			any = true, ++analog;
		if ((bits & MOVESTEP_BITS_ANALOG_LEFT_DELTA) && Set(s->AnalogLeftDelta, Limit(s->AnalogLeftDelta, 10.f)))
			any = true, ++analog;
		if ((bits & MOVESTEP_BITS_ANALOG_PITCH_DELTA) && Set(s->AnalogPitchDelta, StepAngle(s->AnalogPitchDelta)))
			any = true, ++turns;
		if (bits & MOVESTEP_BITS_ANALOG_YAW_DELTA)
		{
			const float from = s->AnalogYawDelta;
			if (Set(s->AnalogYawDelta, StepAngle(from)))
			{
				any = true, ++turns;
				lastFrom = from, lastTo = s->AnalogYawDelta, lastCmd = pCmd->CommandNumber;
			}
		}
	}
	cmds += any ? 1 : 0;
	static ULONGLONG lastLog = 0;
	if (cmds && GetTickCount64() - lastLog > 5000)
	{
		lastLog = GetTickCount64();
		MESSAGE_INFO("[cmd] server sanitizer: %u cmds had values it changes, now predicted as the server runs them (view angle %u, move %u, step when %u, step move %u, step pitch / yaw %u; last yaw delta cmd %u %.3f -> %.3f)",
			cmds, angles, moves, whens, analog, turns, lastCmd, lastFrom, lastTo);
		cmds = angles = moves = whens = analog = turns = 0;
	}
}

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
	// demo: no command goes anywhere, and GetLocalPlayer is whoever you watch: no prediction / trials on him
	if (Interfaces::pEngineClient && Interfaces::pEngineClient->IsPlayingDemo())
	{
		Globals::LocalPlayerPawn = nullptr;
		Globals::LocalPlayerController = nullptr;
		Globals::ActiveWeapon = nullptr;
		oCreateMove(a1, a2, a3);
		return;
	}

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

		CPlayer_WeaponServices* const pServices = Globals::LocalPlayerPawn->IsEntityAlive() ? Globals::LocalPlayerPawn->GetWeaponServices() : nullptr;
		Globals::ActiveWeapon = pServices ? (C_CSWeapon*)EntitySystem::GetEntityByHandle(pServices->GetWeaponHandle()) : nullptr;

		pUserCmd = CUserCmd::GetUserCmd(Globals::LocalPlayerController);
		if (!pUserCmd || !pUserCmd->Base())
			return;
	}

	{
		PERF_SCOPE("cm Prediction::RestoreBeforeMove");
		Prediction::RestoreBeforeMove(pUserCmd);
	}

	const Vector3D* const pView = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles() : nullptr;
	const float yawBefore = pView ? pView->y : 0.f;
	view_flip_cmd(pUserCmd);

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

	SanitizeLikeServer(pUserCmd);

	// what the cmd carries as it goes out, after every module and lua: where the next tick starts
	{
		PERF_SCOPE("cm NoteSent");
		Movement::NoteSent(pUserCmd);
	}
	{
		PERF_SCOPE("cm TickCompareSent ( tickdiag )");
		Prediction::TickCompareSent(pUserCmd);
	}
	{
		PERF_SCOPE("cm CpuTest");
		Prediction::CpuTest(pUserCmd);
	}

	if (const Vector3D* const pViewAfter = pView ? Interfaces::pCSGOInput->GetViewAngles() : nullptr)
		view_flip_features_turned(yawBefore, pViewAfter->y);

}
