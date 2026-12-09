#pragma once

#include "../../../valve/vectors/vectors.h"

class CUserCmd;

struct PredictedState {
	bool Valid = false;
	int Flags = 0;
	Vector3D Velocity; // C_BaseEntity::m_vecAbsVelocity
	Vector3D Origin; // CGameSceneNode::m_vecAbsOrigin
};

class Prediction {
public:
	// call after oCreateMove and after editing pCmd: snapshots Pre, Post = a 1 tick trial of pCmd (state restored after).
	// the engine predicts pCmd itself after CreateMove.
	static void RestoreBeforeMove(CUserCmd* pCmd);
	static bool Run(CUserCmd* pCmd);
	static void RestorePreEntity(const CUserCmd* pCmd);
	static inline PredictedState Pre, Post;
	static inline uint32_t PostCommand = 0; // Post = end of this cmd's tick = start of the next one's
	// pass-1 trial end of cmd (later passes of a cmd find it predicted and run no trial; they do not wipe this)
	static bool TrialEndOf(uint32_t cmd, Vector3D& out) { if (cmd != TrialCommand) return false; out = TrialEnd; return true; }

	// after Run, every CreateMove pass: the server command queue on high ping and the "[prediction] net:" log
	// workMs: this pass's time in our CreateMove before the call
	static void NetTick(CUserCmd* pCmd, double workMs);
	// level shutdown / eject: the queue length the user had
	static void NetRestore();

	// bullet origin the server computes for this cmd's shot (game shoot position history at the cmd's player time); falls back
	// to the drawn eye. Game thread, after oCreateMove.
	static Vector3D ShootPosition(CUserCmd* pCmd);

	// listen server only (server.dll in this process): the server's own copy of this client entity as raw 32-bit words
	// [origin xyz, velocity xyz, base velocity xyz, m_flAccumulatedJumpError, m_flDuckAmount, m_fFlags]; command = the last
	// cmd it ran, so the words are that cmd's end
	static bool ServerPlayerOf(void* clientPawn, uint32_t& command, uint32_t (&words)[12]);

private:
	static inline bool PostNodeValid = false;
	static inline Vector3D PostNode; // node m_vecOrigin after the engine predicted PostCommand
	static inline uint32_t TrialCommand = 0, CorrectionChecked = 0, Checked = 0;
	static inline Vector3D TrialEnd, TrialVelocity;
	static inline uint32_t Corrections = 0;
	static inline float MaxCorrection = 0.f, MaxVelocityCorrection = 0.f;
	static inline uint32_t ShootCalls = 0, ShootMisses = 0;
	static inline float MaxShootDiff = 0.f; // game shoot position vs the drawn eye
};
