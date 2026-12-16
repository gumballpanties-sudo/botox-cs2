#pragma once

// Private to the movement .cpp files: what more than one of them uses.

#include "../features.h"
#include "movement.h"
#include "shared/move_vars.h"

#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/structs/c_user_cmd.h"

#include "../cmd_buttons.h"
#include "../../../valve/interfaces/global_vars.h"

#include <mmsystem.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

using namespace CmdButtons;

namespace MovementInternal
{
	// ---- shared\movement_common.cpp ----

	constexpr uint8_t MOVETYPE_WALK = 2;

	constexpr uint64_t MOVE_KEYS = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;

	struct MoveState
	{
		C_CSPlayerPawn* Pawn = nullptr;
		uint32_t Flags = 0;
		bool OnGround = false;
		bool OnLadder = false;
		Vector3D Origin;
		Vector3D Velocity;
		Vector3D Mins;
		Vector3D Maxs;
		float Gravity = 800.f;
		uint32_t TickBase = 0;
	};

	constexpr float PI_F = 3.14159265358979f;
	constexpr float RAD_TO_DEG = 180.f / PI_F;
	constexpr float DEG_TO_RAD = PI_F / 180.f;
	constexpr float STANDING_HEIGHT = 72.f;

	// the player before this command moved it
	struct PreState
	{
		uint32_t Flags = 0;
		bool OnGround = false;
		Vector3D Origin;
		Vector3D Velocity;           // the networked one
		Vector3D Mins, Maxs;
		float SurfaceFriction = 1.f;
		float DuckAmount = 0.f;
		float MaxSpeed = 250.f;
		float GravityScale = 1.f;
		float Gravity = 800.f;
		Vector3D ViewAngles;         // where the player looked before the aim assist turned anything
		uint64_t Buttons = 0;        // the cmd's buttons as the game built them (before ragebot / anti-aim touched the keys)
		uint64_t HeldBefore = 0;     // m_nButtons: what the previous cmd left held
		float BaseForward = 0.f;     // the cmd's own forward / left / yaw as the game built them
		float BaseLeft = 0.f;
		float BaseYaw = 0.f;
		uint32_t TickBase = 0;       // the tick this cmd runs at (the duck timer of edgebug / pixelsurf)
	};

	struct MoveOffsets
	{
		uint32_t MovementServices = 0, NetworkedVelocity = 0, GravityScale = 0;
		uint32_t MaxSpeed = 0, CmdForward = 0, CmdLeft = 0, SurfaceFriction = 0, Stamina = 0, DuckAmount = 0, Buttons = 0;
	};

	template <typename T>
	T ReadField(uintptr_t base, uint32_t offset, T fallback)
	{
		return (base && offset) ? *reinterpret_cast<T*>(base + offset) : fallback;
	}

	// Where the tick of a cmd starts: the last cmd's forward / left and the keys it left held, read on the first pass over
	// the cmd. The later passes see the services after the prediction of this same cmd: the anti-aim movement fix read
	// "the start" there as this tick's own end ("moving 1/0 from the start 1/-1 ... ends as 1/-1"), harmless while the
	// turned move stays the same, a wrong push every tick with a jitter of 180.
	struct TickStartState
	{
		bool Valid = false;
		uint32_t Command = 0;
		float Forward = 0.f;
		float Left = 0.f;
		uint64_t Held = 0;
	};

	// ---- shared\subtick_steps.cpp ----

	// What the cmds carried as they went out (the end of the last CreateMove pass over each): the server starts a tick
	// from the cmd before it. The services do not show that: at a steady 180 anti-aim they read the game's own move
	// ("start 1/0 ... ends as -1/0", the cmd sent -1/0), close enough for small turns, a mirrored move with spin above
	// about 156 degrees a tick.
	struct SentMove
	{
		bool Valid = false;
		uint32_t Command = 0;
		float Forward = 0.f;
		float Left = 0.f;
		uint64_t Held = 0;
	};

	// The game runs CreateMove more than once for the same command, and the later passes see a player the prediction
	// already moved by it. What the features wrote on the first pass is kept and written again on the later ones.
	struct RecordedStep
	{
		uint64_t Button;
		bool Pressed;
		float When;
		float Forward;
		float Left;
		bool HasButton;
		bool HasAnalog;
		float Pitch = 0.f;
	};

	struct CommandRecord
	{
		bool Valid = false;
		uint32_t Command = 0;
		ULONGLONG Time = 0;
		int StepCount = 0;
		RecordedStep Steps[64] = {};
		bool StripJump = false;
		uint64_t TakenButtons = 0;  // presses of these buttons were taken out of the game's steps
		bool TakenAnalog = false;   // and the analog movement
		bool MoveSet = false;       // the plain forward / left values were written
		float ForwardMove = 0.f;
		float LeftMove = 0.f;
		uint64_t HoldButtons = 0;   // held through the cmd (the risebug's duck)
		uint64_t DropButtons = 0;   // let go
		uint64_t ChangedButtons = 0; // of those, the ones that change in this cmd
		uint64_t StateMask = 0;     // these bits of buttonstate1 / 2 / 3 set outright (jumpbug)
		uint64_t State1 = 0, State2 = 0, State3 = 0;
	};

	// ---- jump\ ----

	struct Landing
	{
		float Fraction = 1.f;
		Vector3D Normal;
	};

	// ---- strafe\auto_strafe.cpp ----

	// the game keeps the last 32 eye positions (one per sub-tick step) to fire from
	constexpr int MAX_SUBTICK_STEPS = 32;

	// decided on the first pass over a cmd, written on every pass after everything else touched the cmd
	struct StrafePlan
	{
		bool Valid = false;
		uint32_t Command = 0;
	};

	// ---- ground\quick_stop.cpp ----

	// what the first pass over a command decided, the later ones see a player that already moved
	struct CounterLatch
	{
		bool Valid = false;
		uint32_t Command = 0;
		bool Active = false;
		float Forward = 0.f;   // in the frame of the real view
		float Left = 0.f;
		float Speed = 0.f;
	};

	// ---- defined in shared\movement_common.cpp ----

	bool BuildState(MoveState& state);
	bool ShouldLog();
	bool TimedTraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace* pTrace);
	const MoveOffsets& GetMoveOffsets();
	float ConVarFloat(const char* name, float fallback);
	bool ConVarBool(const char* name);
	extern TickStartState TickStart;
	void CaptureTickStart(CUserCmd* pCommand);
	bool BuildPreState(const MoveState& state, PreState& pre);
	void AngleVectors2D(float yaw, Vector3D& forward, Vector3D& left);
	float NormalizeYaw(float angle);
	bool LogEvery(ULONGLONG& last, ULONGLONG interval);
	float Speed2D(const Vector3D& v);

	// ---- defined in shared\subtick_steps.cpp ----

	extern uint32_t MoveRebuiltCommand;
	const SentMove* LastSentFor(uint32_t command);
	void TickStartMove(CUserCmd* pCommand, float& forward, float& left);
	extern CommandRecord Record;
	extern PreState Pre;
	extern bool RiseBugActive;
	extern bool HeadSurfActive; // head_surf\head_surf.cpp
	extern bool RunHeld;        // the risebug / head surf / texturebug had the last command's movement: nothing else takes it
	extern bool TricksActive;
	extern bool Replaying;
	extern bool JumpBugActive;
	extern bool EdgeBugActive;
	// edge skip ( edgebug.cpp ): a plan flies this cmd, lips it landed on, cmds the eb / es sounds last rang
	extern bool EdgeSkipActive;
	extern int EdgeSkipFired;
	// corner stuck ( corner_stuck.cpp ): the game's own trial held the hull this cmd; hangs started so far (indicators)
	extern bool CornerStuckHolding;
	extern int CornerStuckFired;
	extern uint32_t EdgeBugSoundCommand, EdgeSkipSoundCommand;
	// every search in a cmd shares 0.3 tick from here
	inline std::chrono::steady_clock::time_point CmdClockStart{};
	extern bool PixelSurfActive;
	extern bool TextureBugActive;
	extern bool PixelRecodeActive; // pixelsurf.cpp has the movement (PixelSurfActive is set with it)
	bool PixelSurfHoldsLanding(uint32_t command); // pixelsurf.cpp: ps bind held, its ride owned a cmd just now (jumpbug stands down)
	CSubtickMoveStep* AddStep(CUserCmd* pCommand, uint64_t button, bool pressed, float when, float forward, float left, bool hasButton, bool hasAnalog, bool record = true);
	void TakeOver(CUserCmd* pCommand, uint64_t buttons, bool analog);
	void AddButtonStep(CUserCmd* pCommand, uint64_t button, bool pressed, float when);
	void WriteHeld(CUserCmd* pCommand, uint64_t buttons, bool held, bool changed);
	void HoldRecorded(CUserCmd* pCommand, uint64_t buttons, bool changed);
	void DropRecorded(CUserCmd* pCommand, uint64_t buttons, bool changed);
	void WriteButtonStates(CUserCmd* pCommand, uint64_t mask, uint64_t state1, uint64_t state2, uint64_t state3);
	void SetBaseMove(CUserCmd* pCommand, float forward, float left);
	int SubtickStepCount(CUserCmd* pCommand);
	void RemoveAngleOnlySteps(CUserCmd* pCommand);
	void FixTickStart(CUserCmd* pCommand);
	bool TricksWanted();
	void ReplayRecord(CUserCmd* pCommand);

	// ---- defined in jump\bhop.cpp ----

	extern uint32_t BhopPressCommand;
	void Bhop(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in jump\jump_bug.cpp, jump_common.cpp ----

	bool PredictLanding(const PreState& pre, bool holdingDuck, Landing& out);
	void JumpBug(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in strafe\auto_strafe.cpp ----

	extern StrafePlan Plan;
	void PlanStrafe(CUserCmd* pCommand, const PreState& pre);
	void EmitStrafe(CUserCmd* pCommand);

	// ---- defined in risebug\risebug.cpp ----

	void RiseBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteRiseBug(CUserCmd* pCommand);
	void DrawRiseBug();
	bool RiseBugRising(); // a planned rise or an edge climb has the cmd, not the glide / creep before it (indicators)
	extern int RiseBugFired;

	// ---- defined in head_surf\head_surf.cpp ----

	void HeadSurf(CUserCmd* pCommand, const PreState& pre);
	bool WriteHeadSurf(CUserCmd* pCommand);
	void HeadSurfWeapon(CUserCmd* pCommand); // RunLast: a weapon switch waits while the head surf owns the cmd
	void HeadSurfNoteSent(CUserCmd* pCommand); // the planned cmd as it leaves (diagnostics)

	// ---- defined in head_surf\head_engine.cpp (hybrid: the leg surf engine's head mode on cmds the head surf does not steer) ----

	bool HeadEngineWanted(uint32_t command); // before HeadSurfActive is cleared for the cmd
	void HeadSurfEngine(CUserCmd* pCommand, const PreState& pre);
	bool WriteHeadSurfRide(CUserCmd* pCommand);
	void DrawHeadSurf();

	// ---- defined in edgebug\edgebug.cpp ----

	void EdgeBugFeedback(uint32_t command, const PreState& pre); // pixelsurf owns this cmd: plan dropped
	void EdgeBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteEdgeAssist(CUserCmd* pCommand);                    // RunLast: this cmd's tape
	bool EdgeAssistMoves(uint32_t command);
	void DrawEdgeBug();

	// ---- defined in pixelsurf\pixelsurf.cpp (the ps / tb binds on the leg surf engine) ----

	void PixelSurfRide(CUserCmd* pCommand, const PreState& pre);
	bool WritePixelSurfRide(CUserCmd* pCommand);
	extern uint32_t LegSurfRanCommand; // the engine already searched this cmd (ps slot): the tb slot does not again
	bool LegSurfBindRun(CUserCmd* pCommand, const PreState& pre, bool leg, bool head, bool bounce = true, bool tb = false); // true: the engine owns the cmd; bounce = the bounce bind may join; tb = tb bind assist knobs
	bool TextureBugHeadOff(uint32_t command, const PreState& pre); // every cmd of the tb bind: true = it lets a head lip go, feet lines only
	extern bool LegSurfHeadWanted; // this cmd's ps / tb engine call searches the head too (hs bind, the old head surf not holding)

	// ---- defined in texturebug\ ----

	extern ULONGLONG TextureBugHitAt; // the last one
	void TextureBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteTextureBug(CUserCmd* pCommand);

	// ---- defined in fireman\fireman.cpp ----
	extern bool FiremanActive;
	void Fireman(CUserCmd* pCommand, bool held, bool sideHeld, const char* owner); // owner != null -> fireman::yield(owner)
	bool WriteFireman(CUserCmd* pCommand);
	void ResetFireman();

	// ---- defined in ground\quick_stop.cpp (OwnMoveKeys: movement.cpp) ----

	extern uint64_t OwnMoveKeys;
	extern CounterLatch Quick;
	void QuickStop(CUserCmd* pCommand);
}

using namespace MovementInternal;
