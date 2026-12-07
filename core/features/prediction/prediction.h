#pragma once

#include "../../../valve/vectors/vectors.h"

class CUserCmd;

// engine2 CNetworkGameClient::ClientSidePredict reason table (1.42.0.1): client_command_tick, postnetupdate, client_frame_simulate
enum class PredictionStage : int {
	CLIENT_COMMAND_TICK = 0,
	POSTNETUPDATE = 1,
	CLIENT_FRAME_SIMULATE = 2,
};

struct PredictedState {
	bool Valid = false;
	int Flags = 0;
	Vector3D Velocity; // C_BaseEntity::m_vecAbsVelocity
	Vector3D Origin; // CGameSceneNode::m_vecAbsOrigin
};

class Prediction {
public:
	static void RunClientPrediction(PredictionStage predictionStage);
	// call after oCreateMove and after editing pCmd: snapshots Pre, lets the engine predict the cmd ring (incl. pCmd), snapshots Post.
	// no manual restore: the engine re-predicts from networked state on its next ClientSidePredict.
	static void RestoreBeforeMove(CUserCmd* pCmd);
	static bool Run(CUserCmd* pCmd);
	static void RestoreAfterMove();
	static void RestorePreEntity(const CUserCmd* pCmd);
	static inline PredictedState Pre, Post;
	static inline uint32_t PostCommand = 0; // Post = end of this cmd's tick = start of the next one's

};
