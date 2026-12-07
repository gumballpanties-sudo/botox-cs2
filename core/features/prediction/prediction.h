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

	// after Run, every CreateMove pass: the server command queue on high ping and the "[prediction] net:" log
	// workMs: this pass's time in our CreateMove before the call
	static void NetTick(CUserCmd* pCmd, double workMs);
	// level shutdown / eject: the queue length the user had
	static void NetRestore();

	// bullet origin the server computes for this cmd's shot (game shoot position history at the cmd's player time); falls back
	// to the drawn eye. Game thread, after oCreateMove.
	static Vector3D ShootPosition(CUserCmd* pCmd);

private:
	static inline bool PostNodeValid = false;
	static inline Vector3D PostNode; // node m_vecOrigin after the engine predicted PostCommand
	static inline uint32_t Corrections = 0;
	static inline float MaxCorrection = 0.f, MaxVelocityCorrection = 0.f;
	static inline uint32_t ShootCalls = 0, ShootMisses = 0;
	static inline float MaxShootDiff = 0.f; // game shoot position vs the drawn eye
};
