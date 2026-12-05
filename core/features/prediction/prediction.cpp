#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"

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

bool Prediction::Run(CUserCmd* pCmd)
{
	Pre = Post = {};
	if (!pCmd || !Globals::LocalPlayerPawn || !NetworkGameClientWrapper::pNetworkGameClientWrapper)
		return false;

	Pre = Capture(Globals::LocalPlayerPawn);
	RunClientPrediction(PredictionStage::CLIENT_COMMAND_TICK);
	Post = Capture(Globals::LocalPlayerPawn);
	PostCommand = pCmd->CommandNumber;
	return Pre.Valid && Post.Valid;
}
