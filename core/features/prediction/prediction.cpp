#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "run_command_trial.h"
#include "net_queue.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kTickInterval = 1.0f / 64.0f;

int s_LastDelta = 0;
uint32_t s_LastPredictedCmd = 0;
void* s_LastPredictedClient = nullptr;
bool s_ShouldRestoreAfterMove = false;

bool AlreadyPredictedThisCmd(const CUserCmd* pCmd, void* pClient, int delta)
{
	return pCmd && delta > 0 && s_LastPredictedClient == pClient && s_LastPredictedCmd == pCmd->CommandNumber;
}

bool CanEnginePredictAfterCreateMove(const CUserCmd* pCmd, int delta)
{
	if (!pCmd || delta <= 0)
		return false;

	// CUserCmd + 0x90: prediction state (2 = unpredicted, engine2!ClientSidePredict will predict after CreateMove returns)
	return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(pCmd) + 0x90) == 2;
}

uint8_t* GetClientPrediction()
{
	static uint8_t* s_Prediction = nullptr;
	if (s_Prediction)
		return s_Prediction;

	HMODULE clientMod = GetModuleHandleA("client.dll");
	if (!clientMod)
		return nullptr;

	using CreateInterfaceFn = void* (*)(const char* name, int* pReturn);
	auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(clientMod, "CreateInterface"));
	if (!create)
		return nullptr;

	s_Prediction = static_cast<uint8_t*>(create("Source2ClientPrediction001", nullptr));
	return s_Prediction;
}

uint8_t* GetPredictionSplit(uint8_t* pPrediction)
{
	if (!pPrediction)
		return nullptr;

	// CPrediction + 0x50: split count, CPrediction + 0x58: pSplit array (verified in client.dll 1.42.0.1)
	const int32_t splitCount = *reinterpret_cast<const int32_t*>(pPrediction + 0x50);
	uint8_t* pSplit = *reinterpret_cast<uint8_t* const*>(pPrediction + 0x58);
	return (splitCount > 0 && pSplit) ? pSplit : nullptr;
}

int ComputeDelta(const uint8_t* pSplit)
{
	if (!pSplit)
		return 0;

	// pSplit + 0x84: m_nServerTickCount, pSplit + 0x88: m_nCurrentTickcount (verified in client.dll 1.42.0.1)
	const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
	const int32_t currentTick = *reinterpret_cast<const int32_t*>(pSplit + 0x88);
	return currentTick - serverTick;
}

void RestoreEntityToSlot(int slot, bool useClientInterpTick)
{
	using SetInterpolationPhaseFn = void(__fastcall*)(void*, float);
	using RestorePredictionEntityFn = void(__fastcall*)(void*, void*, int);
	using GetClientTickFn = int(__fastcall*)(void*);

	static auto SetInterpolationPhase = reinterpret_cast<SetInterpolationPhaseFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 48 81 EC ? ? ? ? 8B 35"));
	static auto RestorePredictionEntity = reinterpret_cast<RestorePredictionEntityFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 44 89 40 18 55 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 48"));

	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	uint8_t* pPrediction = GetClientPrediction();
	uint8_t* pSplit = GetPredictionSplit(pPrediction);
	if (!SetInterpolationPhase || !RestorePredictionEntity || !pClient || !pSplit)
		return;

	int targetTick = 0;
	if (useClientInterpTick)
	{
		// CNetworkGameClient vtable[5] (+0x28): GetClientTick() (verified in client.dll 1.42.0.1)
		const auto vtable = *reinterpret_cast<const uintptr_t* const*>(pClient);
		auto getClientTick = reinterpret_cast<GetClientTickFn>(vtable[5]);
		targetTick = getClientTick(pClient);
	}
	else
	{
		// RestoreBeforeMove must evaluate at the exact uninterpolated tick of `slot` (`m_nServerTickCount + slot + 1`),
		// otherwise GetClientTick() lags on online servers and interpolates m_vecAbsOrigin / m_vecAbsVelocity backwards.
		const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
		targetTick = (slot >= 0) ? (serverTick + slot + 1) : serverTick;
	}

	SetInterpolationPhase(nullptr, static_cast<float>(targetTick) * kTickInterval);
	RestorePredictionEntity(pPrediction, pSplit, slot);
}
} // namespace

// engine2 0x1800642a0 (1.42.0.1) "CNetworkGameClient::ClientSidePredict"(this, reason)
void Prediction::RunClientPrediction(PredictionStage predictionStage)
{
	typedef void(__fastcall* fnClientSidePrediction)(void*, PredictionStage);
	static auto ClientSidePrediction = (fnClientSidePrediction)(Utils::Memory::SignatureScan("engine2.dll", "40 55 41 56 48 83 EC ? 80 B9"));
	if (!ClientSidePrediction || !NetworkGameClientWrapper::pNetworkGameClientWrapper)
		return;

	ClientSidePrediction(NetworkGameClientWrapper::pNetworkGameClientWrapper, predictionStage);
}

static PredictedState Capture(C_CSPlayerPawn* pPawn)
{
	PredictedState state;
	if (!pPawn || !pPawn->GetSceneNode())
		return state;

	state.Valid = true;
	state.Flags = pPawn->GetFlags();
	state.Velocity = pPawn->GetAbsVelocity();
	state.Origin = pPawn->GetSceneNode()->GetAbsOrigin();
	return state;
}

void Prediction::RestoreBeforeMove(CUserCmd* pCmd)
{
	s_ShouldRestoreAfterMove = false;

	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
	{
		s_LastDelta = 0;
		return;
	}

	uint8_t* pSplit = GetPredictionSplit(GetClientPrediction());
	const int delta = ComputeDelta(pSplit);
	if (AlreadyPredictedThisCmd(pCmd, pClient, delta))
		return;

	s_LastDelta = delta;
	RestorePreEntity(pCmd);
}

bool Prediction::Run(CUserCmd* pCmd)
{
	const PredictedState last = Post;
	Pre = Post = {};
	s_ShouldRestoreAfterMove = false;
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
		return false;
	}

	if (AlreadyPredictedThisCmd(pCmd, pClient, s_LastDelta))
		return Pre.Valid && Post.Valid;

	// Preserve CUserCmd prediction flags (+0x8C/+0x90/+0x94, verified in client.dll 0x180BE0B66..0x180BE0B77)
	// so engine2's post-CreateMove ClientSidePredict still predicts pCmd cleanly for camera/rendering.
	auto* raw = reinterpret_cast<uint8_t*>(pCmd);
	const uint8_t savedHasBeenPredicted = raw[0x8C];
	const int32_t savedPredType = *reinterpret_cast<const int32_t*>(raw + 0x90);
	const int32_t savedCmdType = *reinterpret_cast<const int32_t*>(raw + 0x94);

	Pre = Capture(Globals::LocalPlayerPawn);

	// first pass of the next cmd: the engine's start should be where it predicted the last cmd to end. A server snapshot that
	// disagreed makes client.dll PostNetworkDataReceived (0x180be3450) drop every predicted slot and re-predict from the server
	// state (CPrediction::Update 0x180bee010 "full repredict"): that shows here.
	float node[3];
	if (RunCommandTrial::NodeOrigin(Globals::LocalPlayerPawn, node) && PostNodeValid && last.Valid && Pre.Valid && PostCommand + 1 == pCmd->CommandNumber)
	{
		// node origin only: the drawn abs origin interpolates between ticks (12-06 [camera] lines: abs walks, org holds), velocity
		// might too; a velocity-only correction moves the origin one tick later anyway
		const float distance = (Vector3D(node[0], node[1], node[2]) - PostNode).Length();
		const float speed = (Pre.Velocity - last.Velocity).Length();
		if (distance > 0.001f)
		{
			++Corrections;
			MaxCorrection = (std::max)(MaxCorrection, distance);
			MaxVelocityCorrection = (std::max)(MaxVelocityCorrection, speed);
		}
	}

	RunClientPrediction(PredictionStage::CLIENT_COMMAND_TICK);
	Post = Capture(Globals::LocalPlayerPawn);
	PostNodeValid = RunCommandTrial::NodeOrigin(Globals::LocalPlayerPawn, node);
	if (PostNodeValid)
		PostNode = Vector3D(node[0], node[1], node[2]);
	PostCommand = pCmd->CommandNumber;
	s_LastPredictedCmd = pCmd->CommandNumber;
	s_LastPredictedClient = pClient;

	raw[0x8C] = savedHasBeenPredicted;
	*reinterpret_cast<int32_t*>(raw + 0x90) = savedPredType;
	*reinterpret_cast<int32_t*>(raw + 0x94) = savedCmdType;

	s_ShouldRestoreAfterMove = (s_LastDelta > 0 && savedPredType == 2);
	return Pre.Valid && Post.Valid;
}

void Prediction::RestoreAfterMove()
{
	if (!s_ShouldRestoreAfterMove || !Globals::LocalPlayerPawn || !NetworkGameClientWrapper::pNetworkGameClientWrapper)
		return;
	s_ShouldRestoreAfterMove = false;
	RestoreEntityToSlot(s_LastDelta - 1, true);
}

void Prediction::RestorePreEntity(const CUserCmd* pCmd)
{
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
		return;
	const int delta = ComputeDelta(GetPredictionSplit(GetClientPrediction()));
	if (!CanEnginePredictAfterCreateMove(pCmd, delta))
		return;
	const auto* raw = reinterpret_cast<const uint8_t*>(pCmd);
	const bool hasBeenPredicted = raw[0x8C] != 0;
	const int preSlot = hasBeenPredicted ? (delta - 1) : (delta >= 2 ? delta - 2 : -1);
	RestoreEntityToSlot(preSlot, false);
}
}
