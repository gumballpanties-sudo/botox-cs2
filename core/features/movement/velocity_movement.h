#pragma once

#include "movement_internal.h"

// velocity's movement features (resources\velocity reworked main ... features\movement\impl) on solace's framework
namespace MovementInternal
{
	// ---- velocity_common.cpp ----

	bool VelocityKey(std::uint32_t bindVariable); // botox bind: style 0 always (menu closed), 1 hold, 2 toggle
	bool VelocityWanted();                        // any velocity feature on: Run has to build the command
	// velocity's input apply: the game's forward / left steps out, the move as one analog step at the tick's start
	void VelocityMove(CUserCmd* pCommand, float forward, float left, bool record);
	// a jump press of ours in this cmd and its moment (bhop, edge jump, ground press): long / mini jump duck there
	extern uint32_t JumpPressCommand;
	extern float JumpPressWhen;
	void NoteJumpPress(uint32_t command, float when);
	// a jumpbug / edgebug / pixelsurf / risebug / head surf / texturebug has this cmd: the small features keep out
	bool RideOwnsTick(uint32_t command);
	// the game's own jump press step in the cmd (manual +jump), its moment
	bool GameJumpPress(CUserCmd* pCommand, float& when);
	// the step just added (last in the cmd and in Record) goes before the jump step at the same moment
	void PutBeforeJump(CUserCmd* pCommand);

	// ---- velocity_trial.cpp ----

	struct TrialPlayer
	{
		bool Ok = false;
		uint32_t Flags = 0;
		uint8_t MoveType = 0;
		Vector3D Velocity;
		bool HasLanded = false; // m_ModernJump found
		int LandedTick = 0;
		float LandedFrac = 0.f;
		bool HasJumpPress = false; // m_nLastActualJumpPressTick / Frac found
		int JumpPressTick = 0;
		float JumpPressFrac = 0.f;
		int TickBase = 0;          // the controller's m_nTickBase
		float DuckAmount = 0.f;    // m_flDuckAmount
	};
	// the player at the start of pCommand's tick and after one tick of it, run through the game's movement
	bool TrialTick(CUserCmd* pCommand, TrialPlayer& start, TrialPlayer& after);
	// the same with a jump tapped at `when` (taken out again after): true = the jump happened. held = the jump is held: let go
	// and pressed again there. duckPulse = jumpbug's duck too: pressed at 0, let go at `when`
	bool TrialJumpAt(CUserCmd* pCommand, float when, TrialPlayer& after, bool held = false, bool duckPulse = false);

	// ---- velocity_ground.cpp ----

	void SlowWalk(CUserCmd* pCommand, const PreState& pre);
	void EdgeJump(CUserCmd* pCommand, const PreState& pre);
	void EdgeStop(CUserCmd* pCommand, const PreState& pre);
	void FastLadder(CUserCmd* pCommand);

	// ---- velocity_jump.cpp ----

	void CrouchBug(CUserCmd* pCommand, const PreState& pre);
	void DelayHop(CUserCmd* pCommand, const PreState& pre);
	void JumpDuckHold(CUserCmd* pCommand, const PreState& pre);
	void LongJump(CUserCmd* pCommand, const PreState& pre);
	void MiniJump(CUserCmd* pCommand, const PreState& pre);
	void AirDuck(CUserCmd* pCommand, const PreState& pre);
	void AutoDuck(CUserCmd* pCommand, const PreState& pre);
	// the tick lands (FindLanding, once per cmd): the first moment a press in it jumps. false = no landing or no press jumps
	bool LandingJumpAt(CUserCmd* pCommand, float& when);

	// ---- velocity_ladder.cpp ----

	uint8_t MoveTypeNow();
	// edge jump "on ladders": true = it has the cmd (the jump off the ladder's last tick or the tick after)
	bool LadderEdgeJump(CUserCmd* pCommand, const PreState& pre, bool enabled);
	void LadderRegrab(CUserCmd* pCommand, const PreState& pre);

	// ---- velocity_keys.cpp ----

	// only these of your move keys stay in the cmd (the others let go, forward / left from what is left)
	void KeepMoveKeys(CUserCmd* pCommand, const PreState& pre, uint64_t keep);
	// the mouse's yaw since the last cmd (left positive), 0 when the last one is not on record
	float MouseTurn(uint32_t command, float yaw);
	void SnapTap(CUserCmd* pCommand, const PreState& pre);
	void NullStrafes(CUserCmd* pCommand, const PreState& pre);
	void LegitStrafe(CUserCmd* pCommand, const PreState& pre);

	// "performed" signals: the cmd number the trick was actually written into (indicators / sounds read these)
	extern uint32_t EdgeJumpCommand;
	extern uint32_t LadderJumpCommand;
	extern uint32_t LongJumpCommand;
	extern uint32_t MiniJumpCommand;
	extern uint32_t JumpBugCommand;
	extern uint32_t CrouchBugCommand;
	extern uint32_t DelayHopCommand;
	extern uint32_t AirDuckCommand;
	extern uint32_t AutoDuckCommand;
	extern uint32_t NoRegrabCommand;
	extern uint32_t QuickStopCommand;
	extern uint32_t SnapTapCommand;
	extern uint32_t NullStrafeCommand;
	extern uint32_t LegitStrafeCommand;
}
