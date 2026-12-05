// Readable Luxeware movement reference; numerical operation order retained.
#pragma once

#include <cstddef>
#include <cstdint>

// The private copy of the CS2 player movement the luxeware head surf ( wall surf ) plans with ( 0xb06240 and below ).
// Every struct keeps their layout byte for byte ( the offsets are checked below ): the planner hands these around whole and
// the port is checked against their machine code on the same bytes. Float math keeps their order of operations
namespace mori::movement::shared::physics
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

	// Their trace result ( 0xb3e0c0 fills it from the engine CGameTrace )
	struct Trace_t
	{
		Vec_t end{};
		Vec_t normal{};
		float fraction = 1.0f;
		uint8_t startsolid = 0;
		uint8_t _p29[3]{};
		uint64_t entity = 0;
		uint64_t f40 = 0;
		uint64_t f48 = 0;
		uint64_t f56 = 0;
		int32_t f64 = -1;
		int32_t _p68 = 0;
	};

	using TraceFn_t = bool( __fastcall* )( void* pUser , const Vec_t* pStart , const Vec_t* pEnd , const Hull_t* pHull , Trace_t* pOut , float* pFriction );
	using SinCosFn_t = void( __fastcall* )( float flAngle , float* pSin , float* pCos );

	// The trace context of a simulation: the trace , tier0's V_sincosf , the abort flag ( a trace failed ) , the trace count
	// and the surface friction of the last trace
	struct TraceCtx_t
	{
		void* user = nullptr;
		TraceFn_t trace = nullptr;
		SinCosFn_t sincos = nullptr;
		uint8_t abort = 0;
		uint8_t _p25[3]{};
		int32_t traces = 0;
		float friction = 1.0f;
		int32_t _p36 = 0;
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

	// The movement cvars and constants of the player ( 0xb2cc00 , snapshot + 336 )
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
		// 0xb04a10 takes these as one block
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

	struct JumpVars_t
	{
		float gravity;
		float impulse;
		float bhopwindow;
		float spam;
		uint8_t autobhop;
		uint8_t legacy;
	};

	// The per tick part of the state ( state + 184 ): the command side of the movement
	struct Io_t
	{
		int32_t tickbase;
		int32_t tick;
		uint64_t buttons[3];
		Vec_t cmdMove;
		Vec_t lastImpulses;
		uint8_t f56;
		uint8_t notGround;
		uint8_t walkType;
		uint8_t apex;
		float qvz;
		float basevelZ;
		float gravityScale;
		Tick_t landed;
		float landedVz;
		float stashWhen;
		uint8_t useStashed;
		uint8_t _p89[3];
		float stashedUntilFrac;
		float forceWhen[4];
	};

	// The player as their movement sees it ( 0xb05c30 builds it from the snapshot )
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
		// Io_t from here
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

		auto Io() -> Io_t* { return reinterpret_cast<Io_t*>( &tickbase ); }
	};

	// A step of the tick: the stretch between two subtick moves
	struct Step_t
	{
		float start;
		float end;
		float dt;
		float pitch;
		float yaw;
		float fwd;
		float side;
		float up;
		uint64_t held;
		uint64_t pressed;
		uint64_t released;
		float roll;
		int32_t tick;
	};

	struct Steps_t
	{
		Step_t s[72];
		int32_t count;
	};

	// The move of a step ( 0xb05450 builds it )
	struct MoveData_t
	{
		float dt;
		float start;
		float end;
		Vec_t wish;
		float maxspeed;
		float wishdir[2];
		Vec_t accel;
		Vec_t accel2;
		float drop;
		float z0;
		float vz;
		float az;
		float pitch;
		float yaw;
		float roll;
		uint8_t inAir;
		uint8_t duckSlowed;
		uint8_t _p90[6];
	};

	// What a step touched ( 0xb58910 clears it before every step )
	struct StepInfo_t
	{
		uint8_t touched;
		uint8_t touchedStand;
		uint8_t stopped;
		uint8_t landed;
		uint8_t duckChanged;
		uint8_t unducked;
		uint8_t walked;
		uint8_t wasGround;
		uint8_t isGround;
		uint8_t kind;
		uint8_t _p10[2];
		Vec_t normal;
		uint64_t entity;
		int32_t traces;
		int32_t planes;
		uint8_t wall;
		uint8_t _p41[3];
		Vec_t wallNormal;
		uint8_t crease;
		uint8_t _p57[3];
		Vec_t plane1;
		Vec_t plane2;
		Vec_t creaseDir;
		Vec_t hitNormal;
		float hitFraction;
		int32_t hitF64;
		int32_t _p116;
		uint64_t hitF56;
		uint8_t hitStartsolid;
		uint8_t _p129[3];
		Vec_t contact;
		Vec_t delta;
		Vec_t hullOffset;
		uint8_t stopOnHit;
		uint8_t stuck;
		uint8_t _p170[2];
		Vec_t stuckContact;
		Vec_t stuckDelta;
		Vec_t stuckOffset;
		uint8_t jumped;
		uint8_t _p209[3];
		float jumpTime;
	};

	// One step of the record
	struct RecStep_t
	{
		float start;
		float end;
		float originZ;
		float velocityZ;
		float speed;
		uint8_t onGround;
		uint8_t ducked;
		uint8_t walked;
		uint8_t wasGround;
		uint8_t isGround;
		uint8_t kind;
		uint8_t _p26[2];
		float normalZ;
		Vec_t normal;
		Vec_t hitNormal;
		uint64_t entity;
		int32_t traces;
		int32_t _p68;
	};

	using StepCb_t = void( __fastcall* )( void* pUser , Step_t* pStep , State_t* pState );

	// What a tick touched ( 0xb06240 , rec ): the first hit , the stuck move with stop on hit , the first 6 steps
	struct TickRec_t
	{
		int32_t steps;
		uint8_t landed;
		uint8_t touchedStand;
		uint8_t _p6[2];
		int32_t traces;
		int32_t planes;
		uint8_t wall;
		uint8_t _p17[3];
		Vec_t wallNormal;
		Vec_t normal;
		uint8_t crease;
		uint8_t _p45[3];
		Vec_t plane1;
		Vec_t plane2;
		Vec_t creaseDir;
		uint8_t hit;
		uint8_t _p85[3];
		Vec_t hitNormal;
		float hitFraction;
		int32_t hitF64;
		int32_t _p108;
		uint64_t hitF56;
		uint8_t hitStartsolid;
		uint8_t _p121[3];
		Vec_t contact;
		Vec_t delta;
		Vec_t hullOffset;
		uint8_t stopOnHit;
		uint8_t stuck;
		uint8_t _p162[2];
		Vec_t stuckContact;
		Vec_t stuckDelta;
		Vec_t stuckOffset;
		int32_t recSteps;
		int32_t _p204;
		RecStep_t rec[6];
		float jumpStart;
		float airStart;
		StepCb_t cb;
		void* cbUser;
	};

	// A subtick move of the command as the movement splits the tick at it ( 0xb04a10 )
	struct Split_t
	{
		float when;
		int32_t _p4;
		uint64_t button;
		uint8_t pressed;
		uint8_t _p17[3];
		float fwd;
		float side;
		float pitch;
		float yaw;
		int32_t _p36;
	};

	// The command as the movement reads it ( 0xb060c0 from CmdIn_t )
	struct CmdEntry_t
	{
		int32_t flags;
		int32_t _p4;
		uint64_t button;
		uint8_t pressed;
		uint8_t _p17[3];
		float when;
		float fwd;
		float side;
		float dpitch;
		float dyaw;
	};

	struct Cmd_t
	{
		float pitch;
		float yaw;
		int32_t f8;
		int32_t f12;
		int32_t f16;
		int32_t _p20;
		CmdEntry_t e[64];
		int32_t count;
		int32_t _p2588;
		uint64_t buttons[3];
	};

	// The user command the planner writes ( 0xafd5b0 ) and the real command is built from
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

	static_assert( sizeof( Trace_t ) == 72 );
	static_assert( sizeof( TraceCtx_t ) == 40 );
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
	static_assert( sizeof( Io_t ) == 112 );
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
	static_assert( sizeof( Step_t ) == 64 );
	static_assert( offsetof( Steps_t , count ) == 4608 );
	static_assert( sizeof( MoveData_t ) == 96 );
	static_assert( offsetof( StepInfo_t , hitNormal ) == 96 );
	static_assert( offsetof( StepInfo_t , stopOnHit ) == 168 );
	static_assert( sizeof( StepInfo_t ) == 216 );
	static_assert( sizeof( RecStep_t ) == 72 );
	static_assert( offsetof( TickRec_t , hit ) == 84 );
	static_assert( offsetof( TickRec_t , stopOnHit ) == 160 );
	static_assert( offsetof( TickRec_t , recSteps ) == 200 );
	static_assert( offsetof( TickRec_t , jumpStart ) == 640 );
	static_assert( sizeof( TickRec_t ) == 664 );
	static_assert( sizeof( Split_t ) == 40 );
	static_assert( sizeof( Cmd_t ) == 2616 );
	static_assert( sizeof( CmdInEntry_t ) == 40 );
	static_assert( offsetof( CmdIn_t , e ) == 48 );
	static_assert( offsetof( CmdIn_t , count ) == 2864 );
	static_assert( sizeof( CmdIn_t ) == 2880 );

	// 0xaff470 , 0xaff550 , 0xb00040 , 0xb00090
	auto TickNorm( int32_t nTick , float flFrac ) -> Tick_t;
	auto TickSub( Tick_t A , Tick_t B ) -> Tick_t;
	auto TickCmp( Tick_t A , Tick_t B ) -> int;
	auto TimeToTick( float flTime ) -> Tick_t;
	// 0xaff340
	auto Quantize( const Coder_t* pCoder , float flValue ) -> float;
	// 0xaffd10 , 0xaffe90
	auto Normalize( Vec_t* pOut , const Vec_t* pIn ) -> Vec_t*;
	auto Normalize2D( Vec_t* pVec ) -> float;

	// One tick of the player ( 0xb06240 ): the command , the state before , the state after ( and what it touched )
	auto SimTick( TraceCtx_t* pCtx , MoveVars_t* pMv , const State_t* pState , const CmdIn_t* pCmd , State_t* pOut , TickRec_t* pRec ) -> bool;

	// The parts , for the checks against their code
	auto AngleVectors( TraceCtx_t* pCtx , float flPitch , float flYaw , float flRoll , Vec_t* pForward , Vec_t* pRight ) -> void;
	auto CheckVelocity( State_t* pState , float flMaxVelocity ) -> void;
	auto TraceHull( TraceCtx_t* pCtx , const Vec_t* pStart , const Vec_t* pEnd , const Hull_t* pHull , Trace_t* pOut , StepInfo_t* pInfo ) -> bool;
	auto Categorize( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , bool bForce , StepInfo_t* pInfo ) -> bool;
	auto Duck( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool;
	auto CheckJump( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool;
	auto Jump( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool;
	auto WalkMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool;
	auto AirMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , StepInfo_t* pInfo ) -> void;
	auto Accelerate( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , const Vec_t* pWishDir , float flWishSpeed ) -> void;
	auto TryMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , StepInfo_t* pInfo ) -> void;
	auto MoveStep( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , Step_t* pStep , StepInfo_t* pInfo ) -> bool;
	auto BuildSplits( const Cmd_t* pCmd , Io_t* pIo , const JumpVars_t* pJv , Split_t* pOut ) -> int;
	auto BuildSteps( const Split_t* pSplits , int nSplits , const float* pAngles , const Io_t* pIo , bool bSubtickAngles , Step_t* pOut ) -> int;
	// 0xaff7c0: the velocity a tick starts with ( base velocity in , as the server sends it , the fall of the jump )
	auto StartVelocity( MoveVars_t* pMv , State_t* pState , int32_t nTick , Vec_t* pOut , Vec_t* pOut2 ) -> void;
	auto PreTick( MoveVars_t* pMv , State_t* pState , const Cmd_t* pCmd , Io_t* pIo , Steps_t* pSteps ) -> bool;
	auto RunSteps( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , const Cmd_t* pCmd , Io_t* pIo , TickRec_t* pRec , Steps_t* pSteps , bool bStopOnHit ) -> bool;
	auto ParseCmd( const CmdIn_t* pIn , Cmd_t* pOut ) -> bool;
	auto CheckCmd( const Cmd_t* pCmd , const Io_t* pIo ) -> bool;
}
