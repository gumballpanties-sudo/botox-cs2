#pragma once

#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal::Jump
{
	// CS2's modern jump (client 0xb03e00 / 0xb04430): a press counts from a quarter tick before the landing to a tick after it
	// (jumping with the landing's speed), a press within sv_jump_spam_penalty_time of the last one is spam and does nothing
	struct HopState
	{
		uint32_t PressCommand = 0; // our last press
		float PressWhen = 0.f;
	};
	extern HopState Hop;

	float SpamFree(uint32_t command);
	bool OtherOwnsTick();
	bool RideKeepsDuck(uint32_t command);

	namespace NativeJump
	{
		uintptr_t Base();
		bool Trace(uintptr_t base, uintptr_t movement, uintptr_t pawn, const Vector3D* start, const Vector3D* end, const Vector3D* bounds, float& fraction, float normal[3], bool& startSolid);
	}

	// this cmd's landing off the game's movement. The trial leaves m_nLastLandedTick alone (log 12-03: no landing tick found in
	// 100+ hops, every hop paid a ground tick), so a tick that starts in the air and ends on the ground is searched: the first
	// 1/64 where letting go of the held jump and pressing it again jumps (edge jump's search). Once per cmd: jumpbug and bhop
	// share it, later passes too
	struct LandingTick
	{
		uint32_t Command = 0;
		bool Trial = false;
		bool StartGround = false;
		bool Lands = false; // starts in the air, ends on the ground (or a landing recorded)
		bool Found = false; // a press in the tick jumps, first at When
		float When = 1.f;
		float Last = 1.f;   // the last press of the window that still jumps
		float Center = 1.f; // press at m_flLastLandedFrac = the window's middle; the window's first slot is its edge
		float NextJumpFrac = 0.f;
		int LandedBefore = 0, LandedAfter = 0;
		float AfterSpeed = 0.f; // 2D speed at the tick's end, no press (the landing clip in it)
		const char* How = "";
	};

	const LandingTick& FindLanding(CUserCmd* pCommand);
	void ForgetLanding(); // the cmd changed after FindLanding (a duck of ours)
}

namespace MovementInternal
{
	float WeaponMaxSpeed(float servicesMax); // slow_walk.cpp
}
