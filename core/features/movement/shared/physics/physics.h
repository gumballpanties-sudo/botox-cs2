#pragma once

#include <cstddef>
#include <cstdint>

// Every struct keeps its layout byte for byte ( the offsets are checked below ): the planner hands these around whole.
namespace movement::shared::physics
{
	struct Vec_t
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};

	// A moment of the simulation: the tick and the fraction of it ( 0 <= frac < 1 )
	struct Tick_t
	{
		int32_t tick = 0;
		float frac = 0.0f;
	};

	struct Hull_t
	{
		Vec_t mins{};
		Vec_t maxs{};
	};

	// A network float encoder ( CNetworkVelocityVector and friends ): the value as the server sends it
	struct Coder_t
	{
		float low = 0.0f;
		float high = 0.0f;
		double scale = 0.0;
		double inv = 0.0;
		uint8_t bits = 0;
		uint8_t flags = 0;
		uint8_t valid = 0;
		uint8_t _p27[5]{};
	};

	// The movement cvars and constants of the player ( snapshot + 336 )
	struct MoveVars_t
	{
		float gravity = 800.0f;
		float airaccelerate = 12.0f;
		float airmaxwish = 30.0f;
		float maxvelocity = 3500.0f;
		float maxspeed = 320.0f;
		float bounce = 0.0f;
		float walkable = 0.7f;
		float standable = 0.7f;
		float stepsize = 18.0f;
		float staminarecovery = 60.0f;
		float timebetweenducks = 0.4f;
		float friction = 5.2f;
		float stopspeed = 80.0f;
		float accelerate = 5.5f;
		float stepmovevelmin = 0.0f;
		uint8_t jumpprecision = 1;
		uint8_t legacyjump = 0;
		uint8_t optimized = 1;
		uint8_t quantizeinput = 1;
		uint8_t subtickangles = 1;
		uint8_t accelweaponspeed = 1;
		uint8_t enablebhop = 0;
		uint8_t _p67 = 0;
		float jgravity = 800.0f;
		float jumpimpulse = 301.993377f;
		float bhopwindow = 0.0078125f;
		float jumpspam = 0.015625f;
		uint8_t autobhop = 0;
		uint8_t jlegacy = 0;
		uint8_t _p86[2]{};
		float standable2 = 0.7f;
		float stepsize2 = 18.0f;
		float timebetweenducks2 = 0.4f;
		uint8_t _p100[12]{};
		Hull_t hullStand{};
		Hull_t hullDuck{};
		float weaponMaxspeed = 0.0f;
		float curtime = 0.0f;
		Coder_t velCoder[3]{};
		uint8_t coderValid = 0;
		uint8_t _p265[3]{};
		float entFriction = 1.0f;
		// Called in the air move for the yaw of the step ( null in the game's movement )
		void* airCb = nullptr;
		void* airCbUser = nullptr;
		uint8_t jumpEnabled = 0;
		uint8_t _p289[3]{};
		float jumpBlockUntil = 0.0f;
		Coder_t speedCoder{};
	};

	// The player as the movement sees it ( built from the snapshot )
	struct State_t
	{
		Vec_t origin{};
		Vec_t velocity{};
		Vec_t basevel{};
		uint32_t flags = 0;
		uint64_t ground = 0;
		float surfaceFriction = 1.0f;
		float jumpError = 0.0f;
		uint8_t jumpApex = 0;
		uint8_t _p57[3]{};
		float fallVelocity = 0.0f;
		uint8_t ducked = 0;
		uint8_t ducking = 0;
		uint8_t _p66[2]{};
		float duckAmount = 0.0f;
		float duckSpeed = 0.0f;
		float lastDuckTime = 0.0f;
		uint8_t duckOverride = 0;
		uint8_t duckUntilGround = 0;
		uint8_t _p82[2]{};
		float stamina = 0.0f;
		float velocityModifier = 1.0f;
		float gravityScale = 1.0f;
		float maxspeed = 250.0f;
		Tick_t lastLanded{};
		float landedVelZ = 0.0f;
		float landedVelX = 0.0f;
		float landedVelY = 0.0f;
		Tick_t lastJump{};
		float lastJumpVelZ = 0.0f;
		Tick_t lastActualJumpPress{};
		Tick_t lastUsableJumpPress{};
		uint8_t useStashed = 0;
		uint8_t _p149[3]{};
		float stashedUntilFrac = 0.0f;
		float stashedSpeed = 0.0f;
		uint8_t stashChanged = 0;
		uint8_t _p161[3]{};
		float walkWishVel[2]{};
		float lastFullCrouchPos[2]{};
		int32_t tick = 0;
		int32_t tickbase = 0;
		int32_t tick2 = 0;
		uint64_t buttons[3]{};
		Vec_t cmdMove{};
		Vec_t lastImpulses{};
		uint8_t f240 = 0;
		uint8_t f241 = 0;
		uint8_t f242 = 0;
		uint8_t f243 = 0;
		float f244 = 0.0f;
		float f248 = 0.0f;
		float f252 = 0.0f;
		Tick_t f256{};
		float f264 = 0.0f;
		float f268 = 0.0f;
		uint8_t f272 = 0;
		uint8_t _p273[3]{};
		float f276 = 0.0f;
		float forceWhen[4]{};
		uint8_t valid = 0;
		uint8_t _p297[7]{};
	};

	// The user command the planner writes and the real command is built from
	struct CmdInEntry_t
	{
		uint64_t button;
		uint8_t pressed;
		uint8_t _p9[3];
		float when;
		float fwd;
		float side;
		float dyaw;
		uint8_t hasFwd;
		uint8_t hasSide;
		uint8_t hasYaw;
		uint8_t _p31;
		float dpitch;
		uint8_t hasPitch;
		uint8_t _p37[3];
	};

	struct CmdIn_t
	{
		int32_t f0;
		int32_t f4;
		float yaw;
		float pitch;
		int32_t f16;
		int32_t _p20;
		uint64_t buttons[3];
		CmdInEntry_t e[64];
		int32_t order[64];
		int32_t count;
		uint8_t _p2868[12];
	};

	static_assert( sizeof( Coder_t ) == 32 );
	static_assert( offsetof( MoveVars_t , jgravity ) == 68 );
	static_assert( offsetof( MoveVars_t , hullStand ) == 112 );
	static_assert( offsetof( MoveVars_t , weaponMaxspeed ) == 160 );
	static_assert( offsetof( MoveVars_t , velCoder ) == 168 );
	static_assert( offsetof( MoveVars_t , coderValid ) == 264 );
	static_assert( offsetof( MoveVars_t , airCb ) == 272 );
	static_assert( offsetof( MoveVars_t , jumpEnabled ) == 288 );
	static_assert( offsetof( MoveVars_t , speedCoder ) == 296 );
	static_assert( sizeof( MoveVars_t ) == 328 );
	static_assert( offsetof( State_t , ground ) == 40 );
	static_assert( offsetof( State_t , ducked ) == 64 );
	static_assert( offsetof( State_t , lastLanded ) == 100 );
	static_assert( offsetof( State_t , useStashed ) == 148 );
	static_assert( offsetof( State_t , tick ) == 180 );
	static_assert( offsetof( State_t , tickbase ) == 184 );
	static_assert( offsetof( State_t , buttons ) == 192 );
	static_assert( offsetof( State_t , f240 ) == 240 );
	static_assert( offsetof( State_t , forceWhen ) == 280 );
	static_assert( offsetof( State_t , valid ) == 296 );
	static_assert( sizeof( State_t ) == 304 );
	static_assert( sizeof( CmdInEntry_t ) == 40 );
	static_assert( offsetof( CmdIn_t , e ) == 48 );
	static_assert( offsetof( CmdIn_t , count ) == 2864 );
	static_assert( sizeof( CmdIn_t ) == 2880 );

	auto Quantize( const Coder_t* pCoder , float flValue ) -> float;
}
