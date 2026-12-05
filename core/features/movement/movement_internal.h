#pragma once

// Private to the movement .cpp files (the old movement.cpp in pieces): what more than one of them uses. The includes
// are the old movement.cpp's, so every piece sees what it saw before.

#include "../features.h"
#include "movement.h"
#include "solace_vars.h"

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
	// ---- movement_common.cpp ----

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
		float LastForward = 0.f;     // the movement impulses of the previous command
		float LastLeft = 0.f;
		float SurfaceFriction = 1.f;
		float Stamina = 0.f;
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

	struct PortOffsets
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

	// ---- subtick_steps.cpp ----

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
		uint64_t Moments = 0; // the sub-tick moments it splits its tick at (bit n = n/64)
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
		uint64_t StateMask = 0;     // these bits of buttonstate1 / 2 / 3 set outright (mori jumpbug)
		uint64_t State1 = 0, State2 = 0, State3 = 0;
	};

	// ---- jumpbug.cpp ----

	struct Landing
	{
		float Fraction = 1.f;
		Vector3D Normal;
		Vector3D Position;     // the hit point
		Vector3D End;          // the hull's position at the hit
		Vector3D Velocity;     // with half of this tick's gravity
		Vector3D TraceOrigin;
		Vector3D Mins, Maxs;
	};

	// ---- bhop.cpp ----

	// the part of this cmd's tick from the hull coming within 2 units of the ground to our jump: the strafe puts no
	// step in there (any input between landing and the jump lets the ground movement run first)
	struct LandingWindow
	{
		uint32_t Command = 0;
		float From = 1.f;
		float To = 1.f;
	};

	// ---- auto_strafe.cpp ----

	// 8 pieces a tick. The game keeps the last 32 eye positions (one per sub-tick step, weapon services +0xe8) to fire
	// from where the eye was at the moment the shot was seen (the cmd's render tick + fraction, ~2 ticks back). At 16
	// pieces (17 steps and the game's own, ~20 a tick) the 32 only reached 1.6 ticks back: "weapon services didn't find a
	// shoot position history entry for [ #3528 + 0.784 ] -- history only has entries [ #3529 + 0.359 ] to [ #3531 + 0.000 ]"
	// on every shot in the air, and the game fired from its current eye instead (shots landing off while bhopping). At 8
	// (~11 a tick) they reach ~2.9 ticks back.
	constexpr int STRAFE_SEGMENTS = 8;
	constexpr int MAX_SUBTICK_STEPS = 32;

	// one piece of the tick: the view yaw it moves with and the push in that frame (left is positive)
	struct StrafeSegment
	{
		float Yaw = 0.f;
		float Forward = 0.f;
		float Left = 0.f;
	};

	// decided on the first pass over a cmd, written on every pass after everything else touched the cmd
	struct StrafePlan
	{
		bool Valid = false;
		uint32_t Command = 0;
		StrafeSegment Segments[STRAFE_SEGMENTS];
		float StartForward = 0.f;   // what the game starts the tick with
		float StartLeft = 0.f;
		bool Braking = false;
		float Speed = 0.f;
	};

	struct DuckOffsets
	{
		uint32_t Services = 0, Speed = 0, LastDuck = 0;
	};

	// ---- air_sim.cpp ----

	constexpr float WINDOW_LOWER = -8.293333f;    // strafe.one 0x940A34
	constexpr float WINDOW_UPPER = -5.628950f;    // 0x940A30
	constexpr int PREDICTION_MAX_TICKS = 64;      // its radius (0x9C4BE8)

	constexpr float WALL_SCAN = 32.f;             // strafe.one's 32 (0x94090C)

	constexpr float WALL_MAX_NORMAL_Z = 0.7f;     // its k_max_surface_angle: a surface steeper than this is a wall

	struct SimPlayer
	{
		Vector3D Origin;
		Vector3D Velocity;
		bool Ducked = false;
		bool OnGround = false;
	};

	// what stays the same over the simulated ticks
	struct SimWorld
	{
		Vector3D Mins;                     // the hull's sides and bottom
		Vector3D Maxs;                     // standing, 72 high (ducked 54)
		float Gravity = 800.f;             // sv_gravity times the pawn's gravity scale
		float Standable = 0.7f;
		float MaxVelocity = 3500.f;
		float AirAccelerate = 12.f;
		float AirMaxWishSpeed = 30.f;
		float MaxSpeed = 250.f;
		float Friction = 1.f;
		float DuckSpeed = 8.f;             // m_flDuckSpeed: a duck needs 1.5
		int DuckFromTick = 0;              // sv_timebetweenducks after m_flLastDuckTime: the first tick a new duck can start in
		float WindowLower = WINDOW_LOWER;  // strafe.one's window for this gravity
		float WindowUpper = WINDOW_UPPER;
		Vector3D Wish;                     // the push (x / y, unit); none for the edgebug's still passes
		float WishTurn = 0.f;              // degrees the push turns each tick (the edgebug's strafe passes: your mouse)
		int Traces = 0;
	};

	struct PassResult
	{
		bool Found = false;   // ticks in the window with the fall stopped (pixelsurf: two in a row)
		int Tick = 0;         // the first of them, 1 = this cmd's tick
		int Ticks = 0;        // ticks simulated
		bool Landed = false;
		bool Stuck = false;
		int Touches = 0;      // what the moving hull hit
		int FirstTouch = 0;   // the tick of the first hit
		Vector3D Origin;      // where the pass ended
		float VelocityZ = 0.f;
	};

	// The player as the last cmds left it: whether the last tick stopped the fall in the air (an edgebug, the first tick on
	// a pixel) or held it there (a pixelsurf). A tick cut into pieces ends higher than -6.25, so only the window's bottom is
	// used here.
	struct FallState
	{
		bool Valid = false;
		uint32_t Command = 0;
		bool OnGround = false;
		float VelocityZ = 0.f;
		float PreviousZ = 0.f;  // the tick before
		bool Stopped = false;   // falling, higher than the tick before, in the air both times
		bool Surfing = false;   // this and the tick before ended in [window bottom, 0) in the air
	};

	// ---- move_hold.cpp ----

	// the movement edgebug / pixelsurf / texturebug hold for a cmd, written last (RunLast) against the angles the cmd goes
	// out with
	struct MoveHold
	{
		bool Valid = false;
		uint32_t Command = 0;
		bool Slide = false;    // pixelsurf / texturebug: the movement yaw and a sideways push (SurfSlide); else no movement
		bool Own = false;      // edgebug found with your strafe: your movement stays, only the mouse's angle-only steps go
		float SlideYaw = 0.f;
		float SlideLeft = 0.f;
	};

	// ---- wall_slide.cpp ----

	constexpr float PIXELSURF_SCAN = 5.f;
	constexpr float PIXELSURF_MAGIC_ON = 30.006001f;
	constexpr float PIXELSURF_MAGIC_OFF = 29.933001f;
	constexpr float TEXTUREBUG_MAGIC = 27.866333f;

	struct SurfSlide
	{
		bool Found = false;
		Vector3D Normal;       // the wall's
		float Distance = 0.f;  // the hull's gap to it
		bool Below = false;    // found by the scan below the feet (not next to the hull yet)
		bool Side = false;     // the wall is to the right of the yaw along it
		float Parallel = 0.f;  // the yaw along the wall nearest the view
		float Yaw = 0.f;       // the movement yaw
		float Left = 0.f;      // the push in that yaw's frame (+1 left, -1 right)
		bool Aligning = false; // still bringing the hull to the wall
		bool Slipping = false; // the fall held in the window (on the pixel)
		float Turn = 0.f;
		Vector3D Wish;         // the push in the world (unit), for the simulation
	};

	// ---- autostop.cpp ----

	// what the first pass over a command decided, the later ones see a player that already moved
	struct CounterLatch
	{
		bool Valid = false;
		uint32_t Command = 0;
		bool Active = false;
		float Forward = 0.f;   // in the frame of the real view
		float Left = 0.f;
		float Speed = 0.f;
		float ForwardSpeed = 0.f;
		float LeftSpeed = 0.f;
	};

	// ---- defined in movement_common.cpp ----

	bool BuildState(MoveState& state);
	bool ShouldLog();
	bool TimedTraceHull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace* pTrace);
	const PortOffsets& GetPortOffsets();
	float ConVarFloat(const char* name, float fallback);
	bool ConVarBool(const char* name);
	extern TickStartState TickStart;
	void CaptureTickStart(CUserCmd* pCommand);
	bool BuildPreState(const MoveState& state, PreState& pre);
	void AngleVectors2D(float yaw, Vector3D& forward, Vector3D& left);
	float NormalizeYaw(float angle);
	float Dot2D(const Vector3D& a, const Vector3D& b);
	bool LogEvery(ULONGLONG& last, ULONGLONG interval);
	float Speed2D(const Vector3D& v);

	// ---- defined in subtick_steps.cpp ----

	extern uint32_t MoveRebuiltCommand;
	const SentMove* LastSentFor(uint32_t command);
	void TickStartMove(CUserCmd* pCommand, float& forward, float& left);
	extern CommandRecord Record;
	extern PreState Pre;
	extern uint32_t JumpCommand;
	extern uint32_t LandCheckCommand;
	extern bool LandsInTick;
	extern bool RiseBugActive;
	extern bool HeadSurfActive; // head_surf.cpp
	extern bool NoLandActive;   // no_land.cpp
	extern bool RunHeld;        // the risebug / head surf / texturebug had the last command's movement: nothing else takes it
	extern bool PortActive;
	extern bool Replaying;
	extern bool JumpBugActive;
	extern bool EdgeBugActive;
	// csgo begin_cmd_clock: every search in a cmd shares 0.3 tick from here
	inline std::chrono::steady_clock::time_point CmdClockStart{};
	extern bool PixelSurfActive;
	extern bool TextureBugActive;
	extern bool PixelRecodeActive; // pixelsurf_recode.cpp has the movement (PixelSurfActive is set with it)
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
	bool PortWanted();
	void ReplayRecord(CUserCmd* pCommand);

	// ---- defined in bhop.cpp ----

	extern uint32_t BhopPressCommand;
	extern float BhopPressWhen;
	extern LandingWindow BhopWindow;
	float EarliestJump(uint32_t commandNumber);
	void Bhop(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in jumpbug.cpp ----

	bool PredictLanding(const PreState& pre, bool holdingDuck, Landing& out);
	void JumpBug(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in auto_strafe.cpp ----

	void SubtickStrafe(CUserCmd* pCommand, const MoveState& state);
	extern StrafePlan Plan;
	void PlanStrafe(CUserCmd* pCommand, const PreState& pre);
	void EmitStrafe(CUserCmd* pCommand);

	// ---- defined in risebug.cpp ----

	void RiseBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteRiseBug(CUserCmd* pCommand);
	void DrawRiseBug();

	// ---- defined in head_surf.cpp ----

	void HeadSurf(CUserCmd* pCommand, const PreState& pre);
	bool WriteHeadSurf(CUserCmd* pCommand);
	void DrawHeadSurf();

	// ---- defined in no_land.cpp ----

	void NoLand(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in air_sim.cpp ----

	bool HullStuckAt(const Vector3D& origin, const Vector3D& mins, const Vector3D& maxs);
	const DuckOffsets& GetDuckOffsets();
	int PredictionTicks();
	double PredictionClock();
	bool InWindow(const SimWorld& world, float velocityZ);
	Vector3D SimMaxs(const SimWorld& world, bool ducked);
	bool SimTrace(SimWorld& world, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace);
	SimPlayer SimStart(const PreState& pre);
	void BuildSimWorld(const PreState& pre, SimWorld& world);
	bool SimTick(SimWorld& world, SimPlayer& player, bool duck, int tick, int& touches);
	PassResult RunPass(SimWorld& world, const SimPlayer& start, bool duck, int ticks, int inRow, bool startInWindow);
	bool AnythingInReach(SimWorld& world, const SimPlayer& start, int ticks);
	const char* PassName(bool duck);
	bool DuckPassDiffers(const SimWorld& world, const SimPlayer& start, int ticks);
	void DescribePass(const PassResult& result, char* text, size_t size);
	void DescribeDuckPass(const PassResult& result, bool run, char* text, size_t size);
	extern FallState Fall;
	void TrackFall(uint32_t command, const PreState& pre);

	// ---- defined in move_hold.cpp ----

	extern MoveHold Hold;
	void HoldDuck(CUserCmd* pCommand, const PreState& pre, bool duck);
	void HoldNoJump(CUserCmd* pCommand);
	void HoldInputs(CUserCmd* pCommand, const PreState& pre, bool duck, bool strafe);
	bool HoldMovement(CUserCmd* pCommand);

	// ---- defined in wall_slide.cpp ----

	float ParseMagic(const char* text, float fallback);
	bool Slipping(const SimWorld& world, float velocityZ);
	void AimSlide(const PreState& pre, float magic, SurfSlide& out, int forcedSide = -1);
	bool PlanSlide(SimWorld& world, const PreState& pre, bool ducked, float magic, float scanDistance, SurfSlide& out);
	void HoldSlide(CUserCmd* pCommand, const PreState& pre, int duck, const SurfSlide& slide, bool keepJump = false);
	void WriteSlide(CUserCmd* pCommand);

	// ---- defined in edgebug/edgebug.cpp (botox csgo edgebug, style 0) ----

	void EdgeBugFeedback(uint32_t command, const PreState& pre); // pixelsurf owns this cmd: plan dropped
	void EdgeBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteEdgeAssist(CUserCmd* pCommand);                    // RunLast: this cmd's tape
	bool EdgeAssistMoves(uint32_t command);
	void DrawEdgeBug();

	// ---- defined in pixelsurf.cpp ----

	void DescribeSlide(const SurfSlide& slide, char* text, size_t size);
	void PixelSurf(CUserCmd* pCommand, const PreState& pre);

	// ---- defined in pixelsurf_recode.cpp (solace pixelsurf, the one in the chain) ----

	void PixelSurfSolace(CUserCmd* pCommand, const PreState& pre);
	bool WritePixelSurfSolace(CUserCmd* pCommand);
	bool OnPixelSolace(); // locked on a ledge, on its edge

	// ---- defined in mori_ps/ps_native.cpp (Mori pixelsurf, out of the chain since 12-03 eve) ----

	void PixelSurfRecode(CUserCmd* pCommand, const PreState& pre);
	bool WritePixelSurfRecode(CUserCmd* pCommand);
	bool OnPixelRecode(); // bind on
	void DrawMoriPixelSurf();

	// ---- defined in mori_tb/tb_entry.cpp (Mori texturebug, Lumia) ----

	extern ULONGLONG TextureBugHitAt; // the last one
	void TextureBug(CUserCmd* pCommand, const PreState& pre);
	bool WriteTextureBug(CUserCmd* pCommand);

	// ---- defined in mori_fr/native.cpp (Mori fireman) ----
	extern bool FiremanActive;
	void Fireman(CUserCmd* pCommand, bool held, bool sideHeld, const char* owner); // owner != null -> Mori fr::yield(owner)
	bool WriteFireman(CUserCmd* pCommand);
	void ResetFireman();
	void DrawTextureBug();

	// ---- defined in autostop.cpp ----

	extern uint32_t StopRequestedFor;
	extern uint64_t OwnMoveKeys;
	extern CounterLatch Stop;
	extern CounterLatch Quick;
	void ApplyAutoStop(CUserCmd* pCommand);
	void QuickStop(CUserCmd* pCommand);

	// ---- defined in move_fix.cpp ----

	void NoteTurnedEnd(CUserCmd* pCommand, float forward, float left);

	// ---- defined in slide_walk.cpp ----

	void SlideWalk(CUserCmd* pCommand);
	void WatchSlowWalk(CUserCmd* pCommand);

	// ---- defined in jumpscout_air_stop.cpp ----

	void CaptureScoutTick(CUserCmd* pCommand);
	bool WriteAirStop(CUserCmd* pCommand);
}

using namespace MovementInternal;
