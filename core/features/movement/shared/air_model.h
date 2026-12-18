#pragma once

// The game's movement in the air, tick by tick, with the game's own player trace: TryPlayerMove as in client.dll
// (the clip's 1/32, the second bump's 1/32 nudge, z rounded to 1/64 with the rest in m_flAccumulatedJumpError), the air acceleration
// in two halves around the move, the ground check. It gave the user's live rises to 0.1 u/s. A tick is
// one to three traces, so whole falls can be run for many ways to steer.

#include "trick_plan.h"

#include <cmath>
#include <functional>

namespace AirModel
{
	struct Rules
	{
		Vector3D Mins, Maxs;          // the standing hull
		float Gravity = 800.f;
		float Standable = 0.7f;
		float MaxSpeed = 250.f;
		float AirWishSpeed = 30.f;
		float AirAccelerate = 12.f;
		float ApexFloor = -6.25f;     // the jump's apex step splits the move while vz at entry is above this
		bool HoldOnly = false;        // only "does it stay where it is" is asked: a tick ends at the first sweep that moves the hull (its end is then no end)
	};

	struct Player
	{
		Vector3D Origin;
		Vector3D Velocity;
		float Remainder = 0.f;        // m_flAccumulatedJumpError
		float Friction = 1.f;
		bool Ducked = false;
		bool OnGround = false;
		bool Touched = false;         // the last tick met something
		bool Stopped = false;         // the last tick's move ended in a zero exit: velocity exactly 0
		bool ApexPending = false;     // m_bJumpApexPending: the jump's apex step is still to come
	};

	// debug: TryPlayerMove's sweeps while set (one thread, set + clear around one run)
	struct Bump
	{
		Vector3D From, To, Normal;
		float Fraction = 0.f, Counted = 0.f;
		bool Solid = false, Ducked = false;
		Vector3D V;                   // the velocity the sweep moves at
	};
	struct BumpLog
	{
		int Count = 0;
		Bump B[12];
	};
	extern BumpLog* Debug;

	// the hull of now and the convars
	void Build(uintptr_t pawn, uintptr_t services, Rules& out);

	// Into a direction (unit, flat) with a part of the full key (0: nothing pressed); `time`: a piece of a tick.
	// land false: without its ground check (Land)
	void Tick(Rules& world, Player& player, float wishX, float wishY, float strength, float time = 0.015625f, bool land = true);
	void Land(Rules& world, Player& player);

	// the same with nothing in the way
	void Free(const Rules& world, Player& player, float wishX, float wishY, float strength);

	// A tick in two pieces that does what is wanted next to a wall's edge no whole tick catches: every cut is another draw of
	// the bits it hangs on.
	struct Cut
	{
		float X = 0.f, Y = 0.f;       // the direction pressed into
		float At = 0.f;               // of the tick, on the 1/64
		Player End;
	};

	struct CutSearch
	{
		Player Start;
		double NormalX = 0.0, NormalY = 0.0; // out of the wall
		double Gap = 0.0;             // to it
		double OutX = 0.0, OutY = 0.0, OutZ = -1.0; // across the edge, out of the triangle
		double Inside = 0.0;          // how far the corner is from the edge that way
		bool Level = true;            // a level edge: the approach has to be within a 1/32 of the longest one
		uint32_t Seed = 0;
		double UntilMs = 0.0;         // of Clock
		size_t Wanted = 4;
		int Tried = 0;
	};

	void FindCuts(Rules& world, CutSearch& search, double (*clock)(), const std::function<bool(const Player& end)>& accept, std::vector<Cut>& out);

	// ms, QueryPerformanceCounter
	double Clock();
}
