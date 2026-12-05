#pragma once

// The planned movement of a command as solace writes it, shared by its risebug (0x1804d0830, restore 0x1804d5e30, yaw
// 0x1804d5520) and head surf (0x180499070): no forward move, one key (A or D) and a yaw, all of it from 0 of the tick.

#include "solace_common.h"

#include <vector>

namespace SolacePort
{
	constexpr float TICK_F = 0.015625f;

	// the yaw of the move always goes through the first sub-tick step, the view stays (solace's "silent", forced on)
	constexpr bool SILENT = true;

	struct MovePlan
	{
		float Yaw = 0.f;
		float Left = 0.f; // > 0 A, < 0 D, 0 no movement
		float CutTurn = 0.f; // how much the yaw turns at the cut (pawsockshook, the pixelsurf recode)
		float Forward = 0.f; // > 0 W, < 0 S (pawsockshook, the air strafe's diagonal keys; solace's moves leave it 0)
	};

	// what one tick of a trial left
	struct TrialResult
	{
		bool Ok = false;
		Vector3D Origin;
		Vector3D Velocity;
		bool Landed = false;
		bool Ducked = false;
		float Remainder = 0.f;      // Mori: m_flAccumulatedJumpError after the trial
		std::uint64_t TraceId = 0;
		int JumpTick = 0; // m_nLastJumpTick (pawsockshook: a trial that jumped is no rise)
	};

	// the player as a trial's tick left it (solace reads its block 0x180e90c20 there). False: not finite.
	bool ReadAfter(C_CSPlayerPawn* pPawn, uintptr_t services, TrialResult& out);

	// the middle of the hull (0x1804ccbf0 / 0x18049b580)
	float HullCentre(float z, bool ducked);

	// a trace that hit something from outside of it (0x1804ca960 / 0x180494fe0)
	bool StartSolid(const CGameTrace& trace);
	bool ValidHit(const CGameTrace& trace);

	float PositiveOr(float value, float fallback);

	// the game's air acceleration for one command: the wish speed cap and how much speed it adds at most
	void AirMove(uintptr_t services, double& wishSpeed, double& accel);

	// -x, -y or +x, +y exactly for a normal next to an axis
	void SnapAxis(float& x, float& y);

	// The command that changes the speed across a wall by a wanted amount (0x1804d37c0 / 0x180496e70): the wish direction is
	// turned from the wall's normal toward the way along it until the air acceleration gives exactly that much.
	struct AirPlanner
	{
		float NormalX = 0.f;
		float NormalY = 0.f;
		float AlongX = 0.f;
		float AlongY = 0.f;
		Vector3D Velocity;
		double WishSpeed = 30.0;
		double Accel = 0.0;
		float RefYaw = 0.f;
		bool NothingForZero = false; // no change wanted: no key (the head surf's 0x180496e70), else the push along (the risebug's)

		// target > 0: toward the wall. pVelocity: what the player has after the acceleration's first half (gravity not in it).
		bool For(double target, MovePlan& plan, Vector3D* pVelocity = nullptr) const;

	private:
		void WishAt(double angle, bool toward, double& x, double& y) const;
		Vector3D Accelerated(double x, double y) const;
		double GainAt(double angle, bool toward) const;
	};

	// solace 0x1804d3450: a line in the world with a black one 2 px wider under it
	void DrawWorldLine(const Vector3D& from, const Vector3D& to, const Colors& color, float thickness);

	// Nothing of the map between an eye and a place (a wall that is at most `slack` in front of it does not count: the place is on it).
	// Traces: in CreateMove, not while drawing.
	bool SeenFrom(const Vector3D& eye, const Vector3D& point, float slack);

	// the line alone
	void DrawPlainLine(const Vector3D& from, const Vector3D& to, const Colors& color, float thickness);

	// a line from `from` along the unit direction with two head strokes (6 back, 3.5 to the sides)
	void DrawWorldArrow(const Vector3D& from, const Vector3D& direction, float length, const Colors& color);

	// solace 0x1804d5520: the plan that accelerates toward (x, y): the direction is the plan's sideways one, of the two yaws
	// (+-90) the one nearer refYaw
	MovePlan MakePlan(double x, double y, float refYaw, float magnitude);

	// -180 .. 180 the way solace does it
	float WrapYaw(float yaw);

	// the cmd as it is: the buttons, forward / left, the view yaw and the steps (solace keeps them in locals, the restore
	// 0x1804d5e30 writes them back)
	class CommandSave
	{
	public:
		bool Save(CUserCmd* pCommand, float fallbackYaw);
		void Restore(CUserCmd* pCommand) const;

		float ViewYaw() const { return Yaw; }

	private:
		uint64_t Value = 0;
		uint64_t Changed = 0;
		uint64_t Scroll = 0;
		float Forward = 0.f;
		float Left = 0.f;
		float Yaw = 0.f;

		struct Step
		{
			uint64_t Bits;
			uint64_t Buttons;
			bool Pressed;
			float When;
			float Forward;
			float Left;
			float Pitch;
			float YawDelta;
		};

		std::vector<Step> Steps;
	};

	// The keys, the forward / left values and the steps of the plan (0x1804d0830 up to the button state): cut in (0, 1) adds
	// a step there with a left change too small to matter, which makes the game run the tick in two pieces.
	void ApplyMove(CUserCmd* pCommand, float startForward, float startLeft, float viewYaw, const MovePlan& plan, float cut, bool silent);

	// Mori MakeStrafe phases (source_movement/strafe.cpp): from When[i] on the move goes at Yaw[i]; before When[0] at the plan's yaw.
	// When ascending in (0, 1) on the 1/64.
	struct StrafePhases
	{
		static constexpr int MAX = 24;
		float When[MAX] = {};
		float Yaw[MAX] = {};
		int Count = 0;
	};

	// After ApplyMove (no cut): a step at every phase start, each step's yaw change set so the piece it ends moves at its phase's yaw.
	// False: not possible in this cmd.
	bool ApplyPhases(CUserCmd* pCommand, float startYaw, const StrafePhases& phases);

	// Takes the steps out that carry nothing once the plan is in (your mouse's and move keys' steps, emptied by ApplyMove): the
	// game cuts the tick at each of them all the same (pawsockshook; solace leaves them).
	void DropEmptySteps(CUserCmd* pCommand);

	// the cmd's steps for a log line: each one's moment, and what it carries (b buttons, m move change, t turn)
	void DescribeSteps(CUserCmd* pCommand, char* out, size_t size);

	// the nearest yaw that view + change gives exactly (what the silent yaw is written as)
	float ReachableYaw(float viewYaw, float yaw);

	// the base cmd's button state takes the cmd's buttons
	void SyncButtons(CUserCmd* pCommand);

	// a "hit" line in the chat, movement > indicators > detections style (type = e_detection_types)
	void DetectionLine(int type, const char* event);
}
