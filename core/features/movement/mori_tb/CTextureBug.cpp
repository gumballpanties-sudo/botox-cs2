#include "CTextureBug.hpp"
#include "adapter.h"
#include "replay.h"



#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <limits>
#include <tuple>
namespace mori::movement::texturebug
{
using namespace source_move;






static CTextureBug g_CTextureBug{};

// Their constants
static constexpr double TB_PI = 3.141592653589793;
static constexpr double TB_HALF_PI = 1.570796326794897;
static constexpr double TB_SKIN = 0.02734375; // the reject skin: under it the hull holds at the face ( 7/256 )
static constexpr double TB_TIME_CAP = 3.0; // ms
static constexpr float TB_ACQUIRE_GAP = 4.0f;
static constexpr float TB_AIR_PUSHES[12] = { 1.0f , 0.3f , 0.1f , 0.03f , 0.01f , 0.003f , 0.001f , 0.0003f , 0.0001f , 0.00003f , 0.00001f , 0.000003f };

static auto IsGameForeground() -> bool
{
	DWORD dwProcessId = 0;
	GetWindowThreadProcessId( GetForegroundWindow() , &dwProcessId );
	return dwProcessId == GetCurrentProcessId();
}

static auto WantKey(int,int) -> bool {return true;}
static auto IsEdgeBugActive() -> bool {return false;}

static auto IsFinite( const Vector3& vecValue ) -> bool
{
	return std::isfinite( vecValue.m_x ) && std::isfinite( vecValue.m_y ) && std::isfinite( vecValue.m_z );
}

// 0x180375990 with the snap of 0x180201bd0: a normal in the plane , near axis-aligned ones snapped to the axis
static auto NormalizeFlat( float& flX , float& flY ) -> void
{
	const float flLength = std::sqrt( flX * flX + flY * flY );
	flX /= flLength;
	flY /= flLength;

	if ( std::fabs( flX ) < 0.0001f )
	{
		flX = 0.0f;
		flY = SolaceMove::Sign( flY );
	}
	else if ( std::fabs( flY ) < 0.0001f )
	{
		flY = 0.0f;
		flX = SolaceMove::Sign( flX );
	}
}

auto CTextureBug::Unlock() -> void
{
	// 0x1802016c0
	m_bLocked = false;
	m_nPlannedCommand.reset();
	m_bPlannedCatch = false;
	m_HoldGap.reset();
	m_LumiaAnchor={};
	m_StationaryTicks=0;
	m_StationaryOrigin.reset();
	m_ObservedCommand.reset();
	m_LumiaRoute={};m_LumiaCommand=0;m_LumiaLiveHeld=0;
    m_HitInput={};

	if ( m_bAirStuck && Settings::Debug::TextureBugLog )
		DEV_LOG( "[airstuck] released after %d ticks (texture bug lock released)\n" , m_nAirTicks );

	m_bAirStuck = false;
	m_nAirTicks = 0;
	m_nAirHeld = 0;
}

auto CTextureBug::Reset() -> void
{
	m_bActiveThisTick = false;
	m_bStanceSearch = false;
    m_bReverseBrake = false;
	m_bHitThisTick = false;
	m_nCommand.reset();
	m_bActive = false;
	Unlock();
	// m_Luxe.Reset(); // archived standalone type
}

auto CTextureBug::OnRender() -> void
{
#if 0 // Archived standalone Luxeware renderer.
	if ( Settings::Misc::TextureBug && Settings::Misc::TextureBugType == 1 && Settings::Misc::LxTextureBugShowRoute )
		m_Luxe.OnRender();
#endif
}

auto CTextureBug::Notify( const char* szWhat ) -> void
{
	m_bHitThisTick = true;

	if ( Settings::Misc::TextureBugChatLog )
	{
		NotifyHit( szWhat );
	}
}

// 0x180201bd0: a wall in the direction at the height , by the small box: a vertical face the direction looks at ( dot 0.5 ).
// Plane: n . origin of the hull touching it , less 1/32
auto CTextureBug::ProbeWall( const Context_t& Ctx , const Vector3& vecOrigin , const float Dir[2] , float flHeight , float flReach ) -> Wall_t
{
	Wall_t Wall{};

	if ( !SolaceMove::TakeTrace() )
		return Wall;

	const Vector3 vecStart( vecOrigin.m_x , vecOrigin.m_y , vecOrigin.m_z + flHeight );
	const Vector3 vecEnd( vecStart.m_x + Dir[0] * flReach , vecStart.m_y + Dir[1] * flReach , vecStart.m_z );

	CGameTrace Trace{};
	SolaceMove::Trace( vecStart , vecEnd , SolaceMove::PROBE_MINS , SolaceMove::PROBE_MAXS , Trace );

	if ( !SolaceMove::IsHit( Trace ) || std::fabs( Trace.vecNormal.m_z ) > 0.1f ||
	     Trace.vecNormal.m_x * Trace.vecNormal.m_x + Trace.vecNormal.m_y * Trace.vecNormal.m_y < 0.9f )
		return Wall;

	float flNx = Trace.vecNormal.m_x;
	float flNy = Trace.vecNormal.m_y;
	NormalizeFlat( flNx , flNy );

	if ( -Dir[0] * flNx - Dir[1] * flNy < 0.5f )
		return Wall;

	const float flHitX = vecStart.m_x + ( vecEnd.m_x - vecStart.m_x ) * Trace.flFraction;
	const float flHitY = vecStart.m_y + ( vecEnd.m_y - vecStart.m_y ) * Trace.flFraction;
	const float flFace = ( std::fabs( flNy ) + std::fabs( flNx ) ) * -0.125f + ( flHitX * flNx + flHitY * flNy ) - 0.03125f;

	Wall.m_bFound = true;
	Wall.m_flNormal[0] = flNx;
	Wall.m_flNormal[1] = flNy;
	Wall.m_flPlane = Ctx.m_Hull.m_flExtX * std::fabs( flNx ) + Ctx.m_Hull.m_flExtY * std::fabs( flNy ) + flFace;
	return Wall;
}

// 0x180203810: the plane of the face by the hull itself: a sweep from 1/8 off the origin to the face and 7/8 past the gap
auto CTextureBug::HullPlane( const Context_t& Ctx , const Vector3& vecOrigin , const float Normal[2] , double flEstimate , double& flPlane , const SolaceMove::Hull_t* actualHull ) -> bool
{
	if ( !SolaceMove::TakeTrace() )
		return false;

	const float flLength = static_cast<float>( ( std::max )( 0.0 , flEstimate ) ) + 0.125f + 0.75f;
	const Vector3 vecStart( Normal[0] * 0.125f + vecOrigin.m_x , Normal[1] * 0.125f + vecOrigin.m_y , vecOrigin.m_z );
	const Vector3 vecEnd( vecStart.m_x - flLength * Normal[0] , vecStart.m_y - flLength * Normal[1] , vecOrigin.m_z );

	CGameTrace Trace{};
	const auto& hull=actualHull?*actualHull:Ctx.m_Hull;
	SolaceMove::Trace( vecStart , vecEnd , hull.m_vecMins , hull.m_vecMaxs , Trace );

	if ( !SolaceMove::IsHit( Trace ) || !( Trace.flFraction > 0.0f ) || Trace.vecNormal.m_x * Normal[0] + Trace.vecNormal.m_y * Normal[1] < 0.9f ||
	     std::fabs( Trace.vecNormal.m_z ) > 0.2f )
		return false;

	const double flY = ( vecEnd.m_y - vecStart.m_y ) * Trace.flFraction + vecStart.m_y;
	const double flX = ( vecEnd.m_x - vecStart.m_x ) * Trace.flFraction + vecStart.m_x;
	flPlane = Normal[1] * flY + Normal[0] * flX - 0.03125;
	return true;
}

// 0x180201ef0: ground the movement stands on under the hull moved by the offset , within the reach. True without traces left
auto CTextureBug::GroundBelow( const Context_t& Ctx , const Vector3& vecPosition , const float Offset[2] , float flReach ) -> bool
{
	if ( !SolaceMove::TakeTrace() )
		return true;

	const Vector3 vecStart( Offset[0] + vecPosition.m_x , Offset[1] + vecPosition.m_y , vecPosition.m_z + 0.5f );
	const Vector3 vecEnd( vecStart.m_x , vecStart.m_y , vecStart.m_z - ( flReach + 0.5f ) );

	CGameTrace Trace{};
	SolaceMove::Trace( vecStart , vecEnd , Ctx.m_Hull.m_vecMins , Ctx.m_Hull.m_vecMaxs , Trace );

	if ( !SolaceMove::IsHit( Trace ) )
		return false;

	return Trace.vecNormal.m_z >= Ctx.m_flSlope;
}

// 0x1802022f0: the wall goes on 16 above the position
auto CTextureBug::WallAbove( const Context_t& Ctx , const Vector3& vecPosition , const float Normal[2] , double flPlane ) -> bool
{
	const float flGap = static_cast<float>( Normal[1] * vecPosition.m_y + Normal[0] * vecPosition.m_x - flPlane );
	const float flReach = std::fabs( Normal[0] ) * Ctx.m_Hull.m_flExtX + std::fabs( Normal[1] ) * Ctx.m_Hull.m_flExtY + flGap + 2.0f;
	const float Into[2] = { -Normal[0] , -Normal[1] };

	const Wall_t Wall = ProbeWall( Ctx , vecPosition , Into , 16.0f , flReach );
	return Wall.m_bFound && Wall.m_flNormal[0] * Normal[0] + Wall.m_flNormal[1] * Normal[1] > 0.9f;
}

// 0x180205ff0: the input that changes the speed into the wall by the approach ( u/s , + into it ): the push along the
// normal turned toward the tangent until air acceleration gives just the approach , then the yaw of a side key for it
// nearest to the reference yaw
auto CTextureBug::ApproachInput( const Context_t& Ctx , double flApproach ) const -> Input_t
{
	const double flWanted = std::fabs( flApproach );
	if ( !std::isfinite( flApproach ) || flWanted < 0.00001 )
		return Ctx.m_Default;

	const double flSign = flApproach > 0.0 ? -1.0 : 1.0;
	const double flNx = Ctx.m_flNormal[0] , flNy = Ctx.m_flNormal[1];
	const double flTx = Ctx.m_flTangent[0] , flTy = Ctx.m_flTangent[1];
	const double flVx = Ctx.m_vecVelocity.m_x , flVy = Ctx.m_vecVelocity.m_y;
	const double flCap = Ctx.m_flWishCap;
	const double flAccel = Ctx.m_flAccel;

	auto Available = [&]( double flAngle ) -> double
	{
		const double flC = std::cos( flAngle );
		const double flS = std::sin( flAngle );
		const double flDx = flNx * flSign * flC + flTx * flS;
		const double flDy = flNy * flSign * flC + flTy * flS;
		return ( std::min )( flAccel , ( std::max )( flCap - ( flVx * flDx + flVy * flDy ) , 0.0 ) );
	};

	double flDx = 0.0 , flDy = 0.0;

	if ( flWanted >= ( std::min )( flAccel , ( std::max )( flCap - ( flVx * flNx * flSign + flVy * flNy * flSign ) , 0.0 ) ) )
	{
		flDx = flNx * flSign;
		flDy = flNy * flSign;
	}
	else
	{
		// The first of 48 angles to the tangent where the push along the normal is no more than wanted , then 40 halvings
		int k = 0;
		double flHi = std::numeric_limits<double>::quiet_NaN();
		for ( ; k < 48; ++k )
		{
			const double flAngle = static_cast<double>( k + 1 ) * TB_HALF_PI / 48.0;
			if ( !( std::cos( flAngle ) * Available( flAngle ) > flWanted ) )
			{
				flHi = flAngle;
				break;
			}
		}

		if ( !std::isfinite( flHi ) )
			return Ctx.m_Default;

		double flLo = static_cast<double>( k ) * TB_HALF_PI / 48.0;
		for ( int i = 0; i < 40; ++i )
		{
			const double flMid = ( flHi + flLo ) * 0.5;
			if ( std::cos( flMid ) * Available( flMid ) > flWanted )
				flLo = flMid;
			else
				flHi = flMid;
		}

		const double flAngle = ( std::max )( 0.0 , flHi );
		flDx = flNx * flSign * std::cos( flAngle ) + flTx * std::sin( flAngle );
		flDy = flNy * flSign * std::cos( flAngle ) + flTy * std::sin( flAngle );
	}

	const double flDirection = std::atan2( flDy , flDx );
	const double flReference = static_cast<double>( Ctx.m_flReferenceYaw ) * 0.0174532925199433;
	const double flLeft = flDirection - TB_HALF_PI; // left key: the move goes 90 to the left of the yaw
	const double flRight = flDirection + TB_HALF_PI;

	const bool bLeft = std::cos( flLeft - flReference ) >= std::cos( flRight - flReference );

	Input_t Input{};
	Input.m_flYaw = SolaceMove::NormalizeYaw( static_cast<float>( ( bLeft ? flLeft : flRight ) * 57.29577951308232 ) );
	Input.m_flKey = bLeft ? 1.0f : -1.0f;
	return Input;
}

// 0x1802065a0: the air acceleration of one tick of the input
auto CTextureBug::AirAccel( const Context_t& Ctx , const Input_t& Input , float& flX , float& flY ) const -> void
{
	flX = flY = 0.0f;

	if ( Input.m_flKey == 0.0f )
		return;

	const float flWish = ( Input.m_flYaw + ( Input.m_flKey > 0.0f ? 90.0f : -90.0f ) ) * static_cast<float>( TB_PI / 180.0 );
	const float flCos = std::cos( flWish );
	const float flSin = std::sin( flWish );

	const float flAdd = Ctx.m_flWishCap - ( Ctx.m_vecVelocity.m_x * flCos + Ctx.m_vecVelocity.m_y * flSin );
	if ( flAdd > 0.0f )
	{
		const float flSpeed = ( std::min )( Ctx.m_flAccel , flAdd );
		flX = flSpeed * flCos;
		flY = flSpeed * flSin;
	}
}

// 0x1802034a0: the command as the player made it with the side key and yaw , forward 0
auto CTextureBug::WriteInput( Context_t& Ctx , const Input_t& Input ) -> void
{
	if ( Input.m_bOriginal ) {
		if(Ctx.m_bLumia)RestoreMove(Ctx.m_pCmd,Ctx.m_Base);
		return;
	}
	MoveWrite_t Move{};
	Move.m_flCameraYaw = Ctx.m_flCameraYaw;
	Move.m_flYaw = Input.m_flYaw;
	Move.m_flForward = 0.0f;
	Move.m_flLeft = Input.m_flKey;
	Move.m_flOpeningForward = Ctx.m_flOpeningForward;
	Move.m_flOpeningLeft = Ctx.m_flOpeningLeft;
	Move.m_bSilent = Settings::Misc::TextureBugSilent;
	SetStance(Move,Input);
	SetPhases(Move,Input);

	WriteMove( Ctx.m_pCmd , Ctx.m_Base , Move );
}

// 0x180207a80: RunCommand of this command with the input from its start
auto CTextureBug::RunTrial( Context_t& Ctx , const Input_t& Input ) -> Trial_t
{
	const CandidateKey key=InputKey(Input);
	if(const auto *cached=Ctx.m_Cache.find(key)){++decision().cached;return *cached;}
	Trial_t Trial{};
	if(!TimeLeft(Ctx))return Trial;
	++Ctx.m_nSims;
	++decision().evaluated;

	const bool ok=GetCL_Prediction()->Simulate( Ctx.m_pController , Ctx.m_pPawn , Ctx.m_pCmd , 1 , [&]( int ) -> bool
	{
		WriteInput( Ctx , Input );
		return false;
	} ,
	[&]( int ) -> bool
	{
		Trial.m_vecOrigin = PawnOrigin(Ctx.m_pPawn);
		Trial.m_vecVelocity = PawnVelocity(Ctx.m_pPawn);
		Trial.m_bOnGround = ( PawnFlags(Ctx.m_pPawn) & FL_ONGROUND ) != 0;
		Trial.m_bValid = IsFinite( Trial.m_vecOrigin ) && IsFinite( Trial.m_vecVelocity );
        if(Ctx.m_bStanceSearch) {
            Trial.m_flDuck=host().predicted.duck;
            Trial.m_bHullValid=CurrentHull(Ctx.m_pPawn,Trial.m_Hull);
            if(Trial.m_bHullValid)Trial.m_flHullHeight=Trial.m_Hull.m_vecMaxs.m_z;
            else {++decision().stance.hull_unavailable;Trial.m_bValid=false;}
        }
		return true;
	} );
	if(!ok)Trial.m_bValid=false;
	if(ok)Ctx.m_Cache.add(key,Trial);
	return Trial;
}

auto CTextureBug::EndGap( const Context_t& Ctx , const Trial_t& Trial ) const -> double
{
	const float flDot = Ctx.m_flNormal[1] * Trial.m_vecOrigin.m_y + Ctx.m_flNormal[0] * Trial.m_vecOrigin.m_x;
	return static_cast<double>( flDot ) - Ctx.m_flPlane;
}

// 0x180207b50: catch ( the fall stopped in the air , or standing on no ground at the wall ) , landed , touch ( the hull ended
// more than 0.01 farther from the wall than the free move ) or free
auto CTextureBug::Classify( const Context_t& Ctx , const Trial_t& Trial , const Input_t& Input ) -> uint8_t
{
	if ( !Trial.m_bValid )
		return CLASS_INVALID;

	if ( Trial.m_bOnGround )
	{
		if ( !Ctx.m_bFalling )
			return CLASS_LANDED;

		return GroundBelow( Ctx , Trial.m_vecOrigin , Ctx.m_flNormal , 2.0f ) ? CLASS_LANDED : CLASS_CATCH;
	}

	if ( Ctx.m_bFalling && !( Trial.m_vecVelocity.m_z < -Ctx.m_flFallFloor ) )
		return CLASS_CATCH;

	float flAccelX = 0.0f , flAccelY = 0.0f;
	AirAccel( Ctx , Input , flAccelX , flAccelY );

	const float flFreeX = ( flAccelX + Ctx.m_vecVelocity.m_x ) * 0.015625f + Ctx.m_vecOrigin.m_x;
	const float flFreeY = ( flAccelY + Ctx.m_vecVelocity.m_y ) * 0.015625f + Ctx.m_vecOrigin.m_y;

	const double flNx = Ctx.m_flNormal[0] , flNy = Ctx.m_flNormal[1];
	const double flEnd = flNx * Trial.m_vecOrigin.m_x + flNy * Trial.m_vecOrigin.m_y - Ctx.m_flPlane;
	const double flFree = flNx * flFreeX + flNy * flFreeY - Ctx.m_flPlane;

	return flEnd - flFree > 0.01 ? CLASS_TOUCH : CLASS_FREE;
}

auto CTextureBug::TimeLeft( Context_t& Ctx ) -> bool
{
	const double budget=Ctx.m_bLumia?std::clamp(double(Settings::Misc::LumiaTextureBugSearchMs),.5,50.):TB_TIME_CAP;
	const double time=Ctx.m_bLumiaSeed?budget*.5:budget;
	const int sims=Ctx.m_bLumiaSeed?48:Ctx.m_bLumia?LUMIA_TRIAL_CAP:48;
	const int steps=Ctx.m_bLumia?LUMIA_STEP_CAP:192;
	if(Ctx.m_bLumia) {
		unsigned causes=0;
		if(Ctx.m_Timer.Ms()>=time)causes|=limit_time;
		if(Ctx.m_nSims>=sims)causes|=limit_trials;
		if(host().sample.steps>=steps)causes|=limit_steps;
		if(SolaceMove::TracesLeft()<1)causes|=limit_traces;
		if(host().operation_failed||host().fault)causes|=limit_fault;
		if(!causes)return true;
		LumiaLimit(Ctx,causes);Ctx.m_bTimeOut=true;
		if(!Ctx.m_bLumiaSeed) {
			decision().truncated|=(causes&~limit_fault)!=0;
			++decision().rejects[(causes&limit_fault)?7:6];
			decision().rejected=(causes&limit_fault)?"Lumia native prediction fault":
				(causes&limit_time)?"Lumia time allowance exhausted":(causes&limit_trials)?"Lumia trial cap exhausted":
				(causes&limit_steps)?"Lumia native-step cap exhausted":"Lumia trace reserve exhausted";
		}
		return false;
	}
	if ( !host().operation_failed && !host().fault && Ctx.m_Timer.Ms() < time && Ctx.m_nSims < sims && host().sample.steps < steps )
		return true;

	Ctx.m_bTimeOut = true;
	if(!Ctx.m_bLumiaSeed){decision().truncated=true;
		++decision().rejects[6];decision().rejected=Ctx.m_bLumia?"Lumia search limit":"Solace search limit";}
	return false;
}

// Native outcomes decide the winner; the analytic seam solver only supplies
// seeds. Compare a bounded neighborhood and observe closed-loop continuation.
auto CTextureBug::Optimize(Context_t &Ctx) -> void
{
	if(!decision().encoded)return;
	const Input_t seed=Ctx.m_bHave?Ctx.m_Plan:Ctx.m_Default;
	if(Ctx.m_bCatch)Ctx.m_bHave=Ctx.m_bCatch=false;
	Input_t chosen{};Trial_t chosenTrial{};Score best;
	const float tx=Ctx.m_flTangent[0],ty=Ctx.m_flTangent[1];
	auto consider=[&](const Input_t &input) {
		const Trial_t first=RunTrial(Ctx,input);
		if(Classify(Ctx,first,input)!=CLASS_CATCH){++decision().rejects[first.m_bOnGround?1:2];decision().rejected="Solace candidate did not stop falling";return;}
		if(EndGap(Ctx,first)<-.03125 || EndGap(Ctx,first)>.125){++decision().rejects[3];decision().rejected="Solace catch outside contact band";return;}
		double firstPlane=Ctx.m_flPlane;
		if(!HullPlane(Ctx,first.m_vecOrigin,Ctx.m_flNormal,EndGap(Ctx,first),firstPlane)||std::fabs(firstPlane-Ctx.m_flPlane)>.125){++decision().rejects[3];decision().rejected="Solace catch lost its wall face";return;}
		Score score;score.quality=2;score.key={float_key(input.m_flYaw),float_key(input.m_flKey),unsigned(input.m_bOriginal)};
		if(!score.observe(first.m_vecVelocity.m_x,first.m_vecVelocity.m_y,tx,ty,decision().coders))return;
		++decision().compared;
		if(TimeLeft(Ctx)) {
			Context_t follow=Ctx;
			const double target=EndGap(Ctx,first);
			bool held=true;int observed=0;
			++Ctx.m_nSims;++decision().evaluated;
			const bool ok=GetCL_Prediction()->Simulate(Ctx.m_pController,Ctx.m_pPawn,Ctx.m_pCmd,3,[&](int n) {
				if(n==0)WriteInput(Ctx,input);
				else {
					follow.m_vecOrigin=PawnOrigin(Ctx.m_pPawn);follow.m_vecVelocity=PawnVelocity(Ctx.m_pPawn);
					follow.m_flInto=-(follow.m_vecVelocity.m_x*Ctx.m_flNormal[0]+follow.m_vecVelocity.m_y*Ctx.m_flNormal[1]);
					Trial_t state;state.m_vecOrigin=follow.m_vecOrigin;
					const auto next=ApproachInput(follow,(EndGap(Ctx,state)-target)*64.-follow.m_flInto);
					// Future ticks have their own opening analog input. Reusing
					// command zero's opening can add a duplicate move delta.
					if(!CL_Prediction::ReadCmdMove(Ctx.m_pPawn,follow.m_flOpeningForward,follow.m_flOpeningLeft)) {
						host().operation_failed=true;host().sample.reason="Solace continuation opening input unavailable";return true;
					}
					WriteInput(follow,next);
				}
				return host().operation_failed;
			},[&](int n) {
				const auto p=PawnOrigin(Ctx.m_pPawn),v=PawnVelocity(Ctx.m_pPawn);
				Trial_t state;state.m_vecOrigin=p;state.m_vecVelocity=v;
				state.m_bValid=IsFinite(p)&&IsFinite(v);state.m_bOnGround=(PawnFlags(Ctx.m_pPawn)&FL_ONGROUND)!=0;
				if(n==0&&(p.m_x!=first.m_vecOrigin.m_x||p.m_y!=first.m_vecOrigin.m_y||p.m_z!=first.m_vecOrigin.m_z||
					v.m_x!=first.m_vecVelocity.m_x||v.m_y!=first.m_vecVelocity.m_y||v.m_z!=first.m_vecVelocity.m_z||state.m_bOnGround!=first.m_bOnGround)) {
					++decision().rejects[7];decision().rejected="Native first tick changed on repeat";
					host().operation_failed=true;host().sample.reason="Native Texturebug input changed on repeat";return true;
				}
				double plane=Ctx.m_flPlane;
				const bool contact=state.m_bValid&&EndGap(Ctx,state)>=-.03125&&EndGap(Ctx,state)<=.125&&
					HullPlane(Ctx,p,Ctx.m_flNormal,EndGap(Ctx,state),plane)&&std::fabs(plane-Ctx.m_flPlane)<=.125;
				held=held&&contact&&v.m_z>=-Ctx.m_flFallFloor&&(!state.m_bOnGround||!GroundBelow(Ctx,p,Ctx.m_flNormal,2.f));
				if(!score.observe(v.m_x,v.m_y,tx,ty,decision().coders))held=false;
				++observed;return !held||n==2;
			});
			if(!ok)return; // Never publish a candidate through a failed transaction.
			if(held&&observed==3){score.quality=3;score.held_ticks=2;++decision().continuations;}
			else {++decision().rejects[5];decision().rejected="Solace continuation lost contact or resumed falling";}
		}
		if(better(score,best)){best=score;chosen=input;chosenTrial=first;}
	};
	consider(seed);
	// Preserve a player's already-working command before steering it. Distinct
	// floats are evaluated independently even when analytic deltas look equal.
	Input_t original;original.m_bOriginal=true;consider(original);
	for(float offset:{-.005f,.005f,-.05f,.05f,-.5f,.5f}) {
		Input_t input=seed;input.m_bOriginal=false;input.m_flYaw=SolaceMove::NormalizeYaw(seed.m_flYaw+offset);consider(input);
	}
	if(best.quality) {
		Ctx.m_bHave=Ctx.m_bCatch=true;Ctx.m_Plan=chosen;Ctx.m_flPlanGap=EndGap(Ctx,chosenTrial);
		Ctx.m_flPlanApproach=Ctx.m_flGap-Ctx.m_flPlanGap;decision().selected=best;
	}
	else if(Ctx.m_bHave) {
		const auto measured=RunTrial(Ctx,Ctx.m_Plan);
		if(!measured.m_bValid||measured.m_bOnGround){Ctx.m_bHave=false;return;}
		Score approach;approach.quality=1;
		if(approach.observe(measured.m_vecVelocity.m_x,measured.m_vecVelocity.m_y,tx,ty,decision().coders))decision().selected=approach;
		else Ctx.m_bHave=false;
	}
}

auto CTextureBug::Try( Context_t& Ctx , double flApproach , Input_t& Input , Trial_t& Trial ) -> uint8_t
{
	Input = ApproachInput( Ctx , flApproach );
	Trial = RunTrial( Ctx , Input );
	return Classify( Ctx , Trial , Input );
}

// 0x180203d40: the smallest push into the wall ( and brake along it ) of a side key that keeps the hull in the air at the
// wall for the tick
auto CTextureBug::AirStuck( Context_t& Ctx , Input_t& Input ) -> bool
{
	const float Into[2] = { -Ctx.m_flNormal[0] , -Ctx.m_flNormal[1] };
	const float flAlongSign = SolaceMove::Sign( Ctx.m_flAlongSigned );
	const float Along[2] = { flAlongSign * Ctx.m_flPerp[0] , flAlongSign * Ctx.m_flPerp[1] };
	const float flAlong = std::fabs( Ctx.m_flAlongSigned );

	float Brakes[3] = { 0.0f , 0.0f , 0.0f };
	int nBrakes = 1;
	if ( flAlong > 0.5f && Ctx.m_flAccel > 0.0f )
	{
		Brakes[0] = ( std::min )( flAlong / ( Ctx.m_flAccel * 2.0f ) , 1.0f );
		Brakes[1] = ( std::min )( flAlong / ( Ctx.m_flAccel * 1.0f ) , 1.0f );
		nBrakes = 3;
	}

	bool bFound = false;
	Input_t Found{};
	float flFoundPush = 0.0f , flFoundBrake = 0.0f;
	int nTrials = 0;

	auto Trial = [&]( float flPush , float flBrake ) -> void
	{
		if ( bFound || !TimeLeft( Ctx ) )
			return;

		const float flWx = Into[0] * flPush - Along[0] * flBrake;
		const float flWy = Into[1] * flPush - Along[1] * flBrake;
		const double flLength2 = static_cast<double>( flWx ) * flWx + static_cast<double>( flWy ) * flWy;
		if ( !( flLength2 > 0.0 ) )
			return;

		const float flMagnitude = static_cast<float>( ( std::min )( std::sqrt( flLength2 ) , 1.0 ) );
		const double flDirection = std::atan2( static_cast<double>( flWy ) , static_cast<double>( flWx ) );
		const double flReference = static_cast<double>( Ctx.m_flReferenceYaw ) * 0.0174532925199433;
		const double flLeft = flDirection - TB_HALF_PI;
		const double flRight = flDirection + TB_HALF_PI;
		const double flCosLeft = std::cos( flLeft - flReference );
		const double flCosRight = std::cos( flRight - flReference );

		Input_t Try{};
		Try.m_flYaw = SolaceMove::NormalizeYaw( static_cast<float>( ( flCosRight <= flCosLeft ? flLeft : flRight ) * 57.29577951308232 ) );
		Try.m_flKey = flCosLeft < flCosRight ? -flMagnitude : flMagnitude;

		const Trial_t Result = RunTrial( Ctx , Try );
		++nTrials;

		if ( !Result.m_bValid )
			return;

		if ( Result.m_vecVelocity.m_z < -Ctx.m_flFallFloor || Result.m_vecOrigin.m_z < Ctx.m_vecOrigin.m_z - 0.05f )
			return;

		const bool bAir = !Result.m_bOnGround || !GroundBelow( Ctx , Result.m_vecOrigin , Ctx.m_flNormal , 2.0f );
		if ( EndGap( Ctx , Result ) >= TB_SKIN || !bAir )
			return;

		bFound = true;
		Found = Try;
		flFoundPush = flPush;
		flFoundBrake = flBrake;
	};

	// The push of the last tick first
	if ( m_bAirStuck && m_flAirPush > 0.0f )
		Trial( m_flAirPush , flAlong > 0.5f ? m_flAirBrake : 0.0f );

	for ( int k = 0; k < nBrakes && !bFound; ++k )
	{
		for ( const float flPush : TB_AIR_PUSHES )
			Trial( flPush , Brakes[k] );
	}

	if ( !bFound )
	{
		if ( !m_bAirNoPushLogged && Settings::Debug::TextureBugLog )
			DEV_LOG( "[airstuck] no push holds the hull at z %.3f, gap %.5f (%.0f u/s along): %d trials%s\n" , Ctx.m_vecOrigin.m_z , Ctx.m_flGap ,
			         flAlong , nTrials , Ctx.m_bTimeOut ? ", time budget cut" : "" );

		m_bAirNoPushLogged = true;
		return false;
	}

	if ( !m_bAirStuck )
	{
		m_nAirTicks = 0;
		m_bAirHit = false;
		m_flAirZ = Ctx.m_vecOrigin.m_z;

		if ( Settings::Debug::TextureBugLog )
			DEV_LOG( "[airstuck] holding at z %.3f, gap %.5f, push %.6f of a key, brake %.3f (%.0f u/s along), %d trials\n" , Ctx.m_vecOrigin.m_z ,
			         Ctx.m_flGap , flFoundPush , flFoundBrake , flAlong , nTrials );
	}

	// Held at the same height for more than 3 ticks: a hit
	if ( Ctx.m_vecVelocity.m_z < -Ctx.m_flFallFloor || std::fabs( Ctx.m_vecOrigin.m_z - m_flAirZ ) >= 0.25f )
	{
		m_nAirHeld = 0;
	}
	else if ( m_nAirHeld++ >= 3 && !m_bAirHit )
	{
		m_bAirHit = true;

		if ( Settings::Debug::TextureBugLog )
			DEV_LOG( "[airstuck] hit: held at z %.3f for %d ticks\n" , Ctx.m_vecOrigin.m_z , m_nAirHeld );

		Notify( "air stuck" );
	}

	++m_nAirTicks;
	m_bAirStuck = true;
	m_bAirNoPushLogged = false;
	m_flAirPush = flFoundPush;
	m_flAirBrake = flFoundBrake;
	Input = Found;
	return true;
}

// 0x1801fe45d .. 0x1801ff9a0: the sweep of approaches through this tick ( the hull ends on a flat top: the seam ) and the
// tries of RunCommand over it
auto CTextureBug::SeamSweep( Context_t& Ctx ) -> void
{
	const double flGap = Ctx.m_flGap;
	const double flSpacing = Ctx.m_flSpacing;

	if ( !TimeLeft( Ctx ) )
		return;

	const double flFall = static_cast<double>( Ctx.m_flFallVz ) * -0.015625;
	const double flLinear = ( std::min )( flFall * flGap / 40.0 , 0.25 );
	const double flTouch = ( std::min )( flGap + 0.03125 , 0.25 );
	const double flFar = ( std::max )( flTouch , flLinear );

	if ( flFar >= flSpacing * 0.75 && SolaceMove::TracesLeft() < 12 )
	{
		if ( Settings::Debug::TextureBugLog )
		{
			static ULONGLONG nNextLog = 0;
			if ( GetTickCount64() >= nNextLog )
			{
				nNextLog = GetTickCount64() + 1001;
				DEV_LOG( "[texturebug] seam scan skipped: the command's trace budget was spent by earlier assists (%d left)\n" , SolaceMove::TracesLeft() );
			}
		}
		return;
	}

	if ( flFar < flSpacing * 0.75 )
		return;

	// Approaches: fine ones up to the linear reach , the rest geometric up to the far one
	const int nBudget = ( std::min )( SolaceMove::TracesLeft() , 68 );
	const int nRest = nBudget - 4;
	const int nCoarse = ( nRest >= 0 ? nRest : nBudget - 1 ) >> 2;
	const int nMaxFine = nRest - nCoarse;

	// cvttsd2si: out of the int range is INT_MIN
	const double flFineWanted = flLinear / ( flSpacing * 0.5 );
	const int nFineWanted = ( flFineWanted < 2147483648.0 && flFineWanted > -2147483649.0 ) ? static_cast<int>( flFineWanted ) : INT_MIN;
	int nFine = nFineWanted >= 5 ? nFineWanted : 4;
	if ( nMaxFine < nFineWanted )
		nFine = nMaxFine;

	const int nTotal = nCoarse + nFine;
	const double flBase = ( std::min )( ( std::max )( flSpacing * 0.5 , flLinear ) , flFar );

	// The z of the end: rounded to 1/64 with the jump error when the origin is on that grid
	auto* pMovementServices = PawnMovement(Ctx.m_pPawn);
	const float flJumpError = JumpError();
	const float flZ64 = Ctx.m_vecOrigin.m_z * 64.0f;
	const bool bRounded = std::isfinite( flJumpError ) && std::fabs( flJumpError ) < 1.0f && std::nearbyint( flZ64 ) == flZ64;

	std::array<SweepSample_t,64> Samples{};
	int nSamples=0;

	Vector3 vecLast( std::numeric_limits<float>::quiet_NaN() , 0.0f , 0.0f );

	for ( int i = 1; i <= nTotal; ++i )
	{
		if ( !TimeLeft( Ctx ) )
			break;

		const double flDistance = i <= nFine ? static_cast<double>( i ) * flLinear / static_cast<double>( nFine ) :
		                          std::pow( ( std::max )( flFar / flBase , 1.0 ) , static_cast<double>( i - nFine ) / static_cast<double>( nCoarse ) ) * flBase;
		const double flApproach = flDistance * 64.0 - Ctx.m_flInto;

		const Input_t Input = ApproachInput( Ctx , flApproach );
		float flAccelX = 0.0f , flAccelY = 0.0f;
		AirAccel( Ctx , Input , flAccelX , flAccelY );

		float flEndZ = Ctx.m_flFallVz * 0.015625f + Ctx.m_vecOrigin.m_z;
		if ( bRounded )
			flEndZ = static_cast<float>( std::nearbyint( static_cast<double>( flJumpError + flEndZ ) * 64.0 ) * 0.015625 );

		const Vector3 vecEnd( ( flAccelX + Ctx.m_vecVelocity.m_x ) * 0.015625f + Ctx.m_vecOrigin.m_x ,
		                      ( flAccelY + Ctx.m_vecVelocity.m_y ) * 0.015625f + Ctx.m_vecOrigin.m_y , flEndZ );

		if ( !( vecEnd.m_x == vecLast.m_x && vecEnd.m_y == vecLast.m_y && vecEnd.m_z == vecLast.m_z ) )
		{
			vecLast = vecEnd;

			if ( !SolaceMove::TakeTrace() )
				break;

			CGameTrace Trace{};
			SolaceMove::Trace( Ctx.m_vecOrigin , vecEnd , Ctx.m_Hull.m_vecMins , Ctx.m_Hull.m_vecMaxs , Trace );

			uint8_t nClass = 0;
			if ( SolaceMove::IsHit( Trace ) )
			{
				nClass = Trace.vecNormal.m_z >= 0.95f ? 2 : ( Trace.vecNormal.m_z >= Ctx.m_flSlope ? 3 : 1 );
			}

			const double flNewGap = static_cast<double>( Ctx.m_flNormal[1] * vecEnd.m_y + Ctx.m_flNormal[0] * vecEnd.m_x ) - Ctx.m_flPlane;
			const float flFraction = nClass ? Trace.flFraction : 1.0f;

			SweepSample_t Sample{};
			Sample.m_flApproach = flApproach;
			Sample.m_flDistance = flGap - flNewGap;
			Sample.m_nClass = nClass;
			Sample.m_flHitZ = ( vecEnd.m_z - Ctx.m_vecOrigin.m_z ) * flFraction + Ctx.m_vecOrigin.m_z;
			Samples[nSamples++]=Sample;
		}

		if ( nSamples >= 64 )
			break;
	}

	const int nCount = nSamples;
	if ( nCount <= 0 )
		return;

	// The longest run of catching samples: the trace window
	int nFirst = -1 , nWindow = -1 , nWindowLength = 0;
	for ( int i = 0; i < nCount; )
	{
		const uint8_t nClass = Samples[i].m_nClass;
		if ( nFirst < 0 && nClass != 0 )
			nFirst = i;

		if ( nClass == 2 )
		{
			int j = i;
			while ( j < nCount && Samples[j].m_nClass == 2 )
				++j;

			if ( j - i > nWindowLength )
			{
				nWindow = i;
				nWindowLength = j - i;
			}

			i = j;
		}
		else
		{
			++i;
		}
	}

	int nIndex = nWindowLength > 0 ? nWindow + nWindowLength / 2 : ( nFirst >= 0 ? nFirst : nCount / 2 );

	std::array<bool,64> Tried{};

	// 0x1802072c0: one try of a sample , a catch becomes the plan
	auto TrySample = [&]( int nSample ) -> uint8_t
	{
		Tried[nSample] = true;

		Input_t Input{};
		Trial_t Trial{};
		const uint8_t nClass = Try( Ctx , Samples[nSample].m_flApproach , Input , Trial );
		++Ctx.m_nTrials;

		if ( nClass == CLASS_CATCH )
		{
			Ctx.m_Plan = Input;
			Ctx.m_bHave = true;
			Ctx.m_bCatch = true;
			Ctx.m_flPlanGap = EndGap( Ctx , Trial );
			Ctx.m_flPlanApproach = Samples[nSample].m_flDistance;

			if ( Settings::Debug::TextureBugLog )
				DEV_LOG( "[texturebug] catch planned: approach %.6f u/tick (heading yaw %.4f key %+.0f), sim vz %.1f -> %.2f, z %.2f, %d trial(s)\n" ,
				         Samples[nSample].m_flDistance , Input.m_flYaw , Input.m_flKey , Ctx.m_vecVelocity.m_z , Trial.m_vecVelocity.m_z , Trial.m_vecOrigin.m_z ,
				         Ctx.m_nTrials );
		}

		return nClass;
	};

	// Bisection over the samples: touch above , free below
	int nFree = -1 , nTouch = nCount;
	if ( nIndex >= 0 && nIndex < nCount )
	{
		while ( TimeLeft( Ctx ) )
		{
			const uint8_t nClass = TrySample( nIndex );

			if ( nClass == CLASS_TOUCH )
				nTouch = nIndex;
			else if ( nClass == CLASS_FREE )
				nFree = nIndex;
			else
				break;

			if ( Ctx.m_nTrials <= 4 && nTouch - nFree >= 2 )
			{
				nIndex = nFree + ( nTouch - nFree ) / 2;
				if ( nIndex < nTouch )
					continue;
			}

			break;
		}
	}

	// The middle of every run of catching or slanted samples
	if ( !Ctx.m_bCatch && Ctx.m_nTrials <= 7 )
	{
		int i = 0;
		while ( TimeLeft( Ctx ) )
		{
			const uint8_t nClass = Samples[i].m_nClass;
			if ( nClass >= 2 )
			{
				int k = i + 1;
				while ( k < nCount && Samples[k].m_nClass == nClass )
					++k;

				const int nMiddle = i + ( k - i ) / 2;
				if ( !Tried[nMiddle] )
					TrySample( nMiddle );

				i = k;
			}
			else
			{
				++i;
			}

			if ( i >= nCount || Ctx.m_bCatch || Ctx.m_nTrials > 7 )
				break;
		}
	}

	// The geometric samples past the linear reach: their middle , quarters and the last
	int nGeometric = nCount;
	for ( int i = 0; i < nCount; ++i )
	{
		if ( !( flLinear >= Samples[i].m_flDistance ) )
		{
			nGeometric = i;
			break;
		}
	}

	for ( const double flFraction : { 0.5 , 0.25 , 0.75 , -1.0 } )
	{
		if ( Ctx.m_bCatch || Ctx.m_nTrials > 7 || nGeometric >= nCount || !TimeLeft( Ctx ) )
			break;

		const int nSample = flFraction < 0.0 ? nCount - 1 : nGeometric + static_cast<int>( static_cast<double>( nCount - 1 - nGeometric ) * flFraction );
		if ( !Tried[nSample] )
			TrySample( nSample );
	}
}

// 0x1801fe3c0 .. 0x1802016b8: the input of this command
auto CTextureBug::Plan( Context_t& Ctx ) -> void
{
	decision().phase="Solace search";
	const double flGap = Ctx.m_flGap;
	const double flSpacing = Ctx.m_flSpacing;
	const double flHover = Ctx.m_flHover;

	auto Record = [&]( const Input_t& Input , const Trial_t& Trial ) -> double
	{
		const double flEnd = EndGap( Ctx , Trial );
		Ctx.m_Plan = Input;
		Ctx.m_bHave = true;
		Ctx.m_flPlanGap = flEnd;
		return flEnd;
	};

	auto Planned = [&]( const Input_t& Input , const Trial_t& Trial , const char* szHow ) -> void
	{
		const double flEnd = Record( Input , Trial );
		Ctx.m_bCatch = true;
		Ctx.m_flPlanApproach = flGap - flEnd;

		if ( Settings::Debug::TextureBugLog )
			DEV_LOG( "[texturebug] catch planned (%s): gap %.5f -> %.5f, sim vz %.1f -> %.2f, z %.2f\n" , szHow , flGap , flEnd , Ctx.m_flFallVz ,
			         Trial.m_vecVelocity.m_z , Trial.m_vecOrigin.m_z );
	};
	// Use the same gap controller that was measured after the previous catch.
	// It is only a proposal: test it again against this command's fresh root.
	// A new entry sweep used to replace that continuation immediately.
	if(m_bLocked&&m_HoldGap&&m_nHits>0&&Ctx.m_flGap>-.03125&&Ctx.m_flGap<=.125&&
	   std::fabs(Ctx.m_vecVelocity.m_z)<=Ctx.m_flFallFloor&&TimeLeft(Ctx)) {
		decision().holding=true;decision().hold_gap=*m_HoldGap;
		Input_t input{};Trial_t trial{};
		const auto kind=Try(Ctx,(flGap-*m_HoldGap)*64.-Ctx.m_flInto,input,trial);
		if(kind==CLASS_CATCH&&EndGap(Ctx,trial)>=-.03125&&EndGap(Ctx,trial)<=.125) {
			decision().retained_hold=true;Planned(input,trial,"revalidated continuation");return;
		}
		++decision().rejects[5];decision().rejected="Previous Solace hold no longer catches";
	}

	// The sweep and its tries , falling in the hover band
	if ( Ctx.m_bFalling && flGap > 0.0 && !( flHover + 0.0008 + 0.002 < flGap ) )
		SeamSweep( Ctx );

	if ( Ctx.m_bHave )
		return;

	// After a hit: the gap held inside the reject skin
	if ( Ctx.m_bFalling && flGap > 0.0 && flGap < TB_SKIN && m_nHits > 0 && Ctx.m_vecVelocity.m_z > Ctx.m_flHalfGravity * -3.0f )
	{
		double flFrom = -1.0;
		bool bGiveUp = false;
		Input_t Input{};
		Trial_t Trial{};

		if ( !( flSpacing * 0.5 > flGap + 1.0 ) && TimeLeft( Ctx ) )
		{
			flFrom = flGap;
			const uint8_t nClass = Try( Ctx , ( flGap - flFrom ) * 64.0 - Ctx.m_flInto , Input , Trial );

			if ( nClass == CLASS_CATCH )
			{
				Planned( Input , Trial , "held inside reject_skin" );
				return;
			}

			bGiveUp = ( nClass & 5 ) != 1;
		}

		if ( !bGiveUp )
		{
			bool bSecond = true;
			double flTarget = ( flGap + TB_SKIN ) * 0.5;

			if ( !( flTarget >= TB_SKIN || flGap > flTarget || flSpacing * 0.5 > flTarget - flFrom ) && TimeLeft( Ctx ) )
			{
				const uint8_t nClass = Try( Ctx , ( flGap - flTarget ) * 64.0 - Ctx.m_flInto , Input , Trial );

				if ( nClass == CLASS_CATCH )
				{
					Planned( Input , Trial , "held inside reject_skin" );
					return;
				}

				bSecond = ( nClass & 5 ) == 1;
			}

			if ( bSecond )
			{
				flTarget = TB_SKIN - flSpacing;

				if ( !( flTarget >= TB_SKIN || flGap > flTarget || flSpacing * 0.5 > flTarget - flFrom ) && TimeLeft( Ctx ) &&
				     Try( Ctx , ( flGap - flTarget ) * 64.0 - Ctx.m_flInto , Input , Trial ) == CLASS_CATCH )
				{
					Planned( Input , Trial , "held inside reject_skin" );
					return;
				}
			}
		}
	}

	const double flMinGap = ( std::max )( flSpacing * 4.0 , 0.003 );

	// Creeping in: 1/100 of the gap per tick toward the hover band , corrected once by the result
	if ( !( flHover + 0.0008 < flGap || flGap <= flSpacing + flMinGap ) )
	{
		double flStep = ( std::min )( ( std::max )( 0.5 , std::fabs( static_cast<double>( Ctx.m_flFallVz ) ) * 0.015625 ) * flGap / 100.0 , flGap - flMinGap );
		const double flLow = flMinGap * 0.5;

		for ( int i = 0; i < 3; ++i )
		{
			if ( !TimeLeft( Ctx ) || flStep < flSpacing || Ctx.m_bHave )
				break;

			const double flApproach = flStep * 64.0 - Ctx.m_flInto;
			Input_t Input{};
			Trial_t Trial{};
			const uint8_t nClass = Try( Ctx , flApproach , Input , Trial );

			if ( nClass == CLASS_CATCH )
			{
				Planned( Input , Trial , "creeping in" );
			}
			else if ( nClass == CLASS_FREE )
			{
				const double flExpected = flGap - flStep;
				const double flGot = EndGap( Ctx , Trial );

				bool bCorrect = true;
				if ( flGot > flLow && flSpacing * -0.5 + flGap > flGot )
				{
					Record( Input , Trial );
					bCorrect = ( std::max )( flStep * 0.25 , flSpacing * 1.5 ) < std::fabs( flGot - flExpected );
				}

				if ( bCorrect )
				{
					Input_t Second{};
					Trial_t SecondTrial{};
					const uint8_t nSecond = Try( Ctx , flApproach + ( flGot - flExpected ) * 64.0 , Second , SecondTrial );

					if ( nSecond == CLASS_CATCH )
					{
						Planned( Second , SecondTrial , "creeping in" );
					}
					else if ( nSecond == CLASS_FREE )
					{
						const double flSecondGot = EndGap( Ctx , SecondTrial );
						if ( flSecondGot > flLow && flSpacing * -0.5 + flGap > flSecondGot )
							Record( Second , SecondTrial );
					}
				}
			}

			flStep *= 0.5;
		}

		if ( Ctx.m_bHave )
		{
			if ( !Ctx.m_bCatch )
				Ctx.m_flPlanApproach = flGap - Ctx.m_flPlanGap;

			return;
		}
	}

	// To the hover target: up to 4 tries , each corrected by the last end gap
	const double flTarget = flGap - flHover > 0.25 ? flGap - 0.25 : ( std::min )( ( std::max )( flMinGap , flGap ) , flHover );
	const double flTolerance = ( std::max )( flSpacing * 1.5 , 0.000015 );
	const double flFloor = ( std::min )( flTarget - flTolerance , TB_SKIN );

	double flApproach = ( flGap - flTarget ) * 64.0 - Ctx.m_flInto;
	double flBest = std::numeric_limits<double>::infinity();

	for ( int k = 0; k < 4; ++k )
	{
		if ( !TimeLeft( Ctx ) )
			break;

		Input_t Input{};
		Trial_t Trial{};
		const uint8_t nClass = Try( Ctx , flApproach , Input , Trial );

		if ( nClass == CLASS_INVALID )
			break;

		if ( nClass == CLASS_LANDED )
		{
			Record( Input , Trial );
			break;
		}

		if ( nClass == CLASS_CATCH )
		{
			Planned( Input , Trial , "hover" );
			break;
		}

		const double flEnd = EndGap( Ctx , Trial );
		const double flError = flEnd - flTarget;

		if ( nClass == CLASS_TOUCH )
		{
			if ( k == 3 )
				break;

			flApproach -= ( std::max )( flError * 64.0 , 0.5 );
			continue;
		}

		// Free
		if ( flEnd >= flFloor )
		{
			const double flMiss = std::fabs( flError );

			if ( k == 0 ? std::isfinite( flMiss ) : flBest > flMiss )
			{
				Record( Input , Trial );
				flBest = flMiss;
			}

			if ( k == 3 || flTolerance >= flMiss )
				break;
		}
		else if ( k == 3 )
		{
			break;
		}

		flApproach += flError * 64.0;
	}

	if ( Ctx.m_bHave && !Ctx.m_bCatch )
		Ctx.m_flPlanApproach = flGap - Ctx.m_flPlanGap;
}

auto CTextureBug::OnCreateMove( CUserCmd* pUserCmd ) -> void
{
 SolveCommand(pUserCmd,Settings::Misc::TextureBug&&WantKey(Settings::Misc::TextureBugMode,Settings::Misc::TextureBugKey),
   Settings::Misc::AirStuck&&WantKey(Settings::Misc::AirStuckMode,Settings::Misc::AirStuckKey));
}
void CTextureBug::SolveCommand(CUserCmd* pUserCmd,bool bTextureBug,bool bAirStuck,bool bStanceSearch,bool bReverseBrake)
{
 if(m_bStanceSearch!=bStanceSearch||m_bReverseBrake!=bReverseBrake)Reset();
 m_bStanceSearch=bStanceSearch;
 m_bReverseBrake=bReverseBrake;
 m_bActiveThisTick=false;m_bHitThisTick=false;

	if ( !pUserCmd || !( bTextureBug || bAirStuck ) )
	{
		Reset();
		return;
	}

#if 0 // Archived standalone Luxeware dispatch. Shared Lumia helpers remain active.
	// Type luxeware ( Movement.TextureBug* , detect 0xb93fa0 , exec 0xba76a0 ): CLuxeTextureBug. Air stuck stays solace
	if ( Settings::Misc::TextureBugType == 1 && bTextureBug )
	{
		if ( m_bActive || m_bLocked )
		{
			m_bActive = false;
			Unlock();
		}

		m_nCommand.reset();

		// 0xba76a0: the edge bug and pixel surf own the command first
		if ( IsEdgeBugActive() || false )
		{
			m_Luxe.Reset();
			return;
		}

		// Movement.TextureBug*: advanced , search ms ( 0.5 .. 50 ) , needs keys. The entry p 27.2 and the hold p 30.006 are
		// the arguments of the dispatcher ( 0x48400 )
		CLuxeTextureBug::Config_t Config{};
		Config.m_bAdvanced = Settings::Misc::LxTextureBugAdvanced;
		Config.m_bNeedsKeys = Settings::Misc::LxTextureBugNeedsKeys;
		Config.m_bChatLog = Settings::Misc::TextureBugChatLog;
		Config.m_bLog = Settings::Debug::TextureBugLog;
		Config.m_flSearchMs = std::clamp( Settings::Misc::LxTextureBugSearchMs , 0.5f , 50.0f );
		Config.m_bLongHold = Settings::Misc::LxTextureBugLongHold;
		Config.m_flGrabRange = std::clamp( Settings::Misc::LxTextureBugGrabRange , 16.0f , 512.0f );
		Config.m_nHoldTicks = std::clamp( Settings::Misc::LxTextureBugHoldTicks , 0 , 38 );
		Config.m_nHoldVariants = std::clamp( Settings::Misc::LxTextureBugHoldVariants , 1 , 5 );

		m_Luxe.OnCreateMove( pUserCmd , Config );
		m_bActiveThisTick = m_Luxe.IsActiveThisTick();
		m_bHitThisTick = m_Luxe.IsHitThisTick();
		return;
	}

	m_Luxe.Reset();

#endif

	auto* pLocal = Players()->GetLocalPlayerPawn();
	auto* pController = Players()->GetLocalPlayerController();
	if ( !pLocal || !pController || !Players()->IsLocalPlayerAlive() || !PawnMovement(pLocal) )
	{
		Reset();
		return;
	}

	auto* pPrediction = GetCL_Prediction();
	const uint32_t nCommand = GetCL_Command()->GetNumber();
	const bool bNewCommand = !m_nCommand || *m_nCommand != nCommand;
	m_nCommand = nCommand;

	// Other frames of the command: its input again over what the player added
	if ( !bNewCommand )
	{
		if ( m_bActive && m_bLocked && !IsEdgeBugActive() && !false )
		{
			MoveWrite_t Move{};
			Move.m_flCameraYaw = CmdViewYaw( pUserCmd , m_flCameraYaw );
			Move.m_flYaw = m_Input.m_flYaw;
			Move.m_flForward = 0.0f;
			Move.m_flLeft = m_Input.m_flKey;
			Move.m_flOpeningForward = m_flOpeningForward;
			Move.m_flOpeningLeft = m_flOpeningLeft;
			Move.m_bSilent = Settings::Misc::TextureBugSilent;
			SetStance(Move,m_Input);
			SetPhases(Move,m_Input);
			if(Settings::Misc::TextureBugType==lumia&&Settings::Debug::TextureBugLog) {
				auto& y=decision().yaw_intent;y.context=y.selected=y.rebuild=true;
				y.camera=Move.m_flCameraYaw;y.target=m_Input.m_flYaw;y.key=m_Input.m_flKey;y.original=m_Input.m_bOriginal;
				y.when=m_Input.m_flPhaseWhen;y.phase_yaw=m_Input.m_flPhaseYaw;y.silent=Move.m_bSilent;
				y.subtick=GetCL_MoveVars()->SubtickViewAngles();y.opening_forward=m_flOpeningForward;y.opening_left=m_flOpeningLeft;
				y.wall=true;y.normal={m_flNormal[0],m_flNormal[1]};
			}

			if(!m_Input.m_bOriginal){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));WriteMove(pUserCmd,base,Move);}
			else if(Settings::Misc::TextureBugType==lumia){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));RestoreMove(pUserCmd,base);}
			if(m_LumiaRoute.rise_assisted) {
				if(!pPrediction->Repredict(pController,pLocal,pUserCmd)||!LumiaWitness()) {
					host().operation_failed=true;host().sample.reason="AirStuck rise replay no longer matches its native witness";return;
				}
				RecordPublished("AirStuck rise replay verified");
			}
			m_bActiveThisTick = true;
            if(Settings::Misc::TextureBugChatLog&&!Settings::Misc::LumiaAirStuck&&!host().fault&&!host().operation_failed)
                m_HitInput=hit_input(nCommand,capture_yaw(pUserCmd));
		}

		return;
	}

	m_bActive = false;
	SolaceMove::BeginCommand( nCommand );

	const bool bPreState = pPrediction->IsValid();
	const uint8_t nMoveType = bPreState ? pPrediction->GetPreActualMoveType() : static_cast<uint8_t>( PawnMoveType(pLocal) );

	// 0x1801f9890: ladder or noclip
	if ( nMoveType == MOVETYPE_LADDER || nMoveType == MOVETYPE_NOCLIP )
	{
		host().sample.reason="Solace requires walking movement";
		Unlock();
		return;
	}

	// 0x1801fa3f7: the edge bug or pixel surf own the command
	if ( IsEdgeBugActive() || false )
	{
		Unlock();
		return;
	}

	Context_t Ctx{};
	Ctx.m_bLumia=true; // standalone Solace is archived; Lumia still uses shared routines
	Ctx.m_bStationary=Ctx.m_bLumia&&Settings::Misc::LumiaAirStuck;
	Ctx.m_bAutoCrouch=!Ctx.m_bStationary&&!bStanceSearch&&Settings::Misc::LumiaAutoCrouch;
	Ctx.m_bStanceSearch=bStanceSearch&&!Ctx.m_bStationary;
    Ctx.m_bReverseBrake=bReverseBrake;
	Ctx.m_pCmd = pUserCmd;
	Ctx.m_pController = pController;
	Ctx.m_pPawn = pLocal;
	Ctx.m_vecOrigin = pPrediction->GetStartOrigin();
	Ctx.m_vecVelocity = pPrediction->GetStartVelocity();

	if ( !IsFinite( Ctx.m_vecOrigin ) || !IsFinite( Ctx.m_vecVelocity ) )
	{
		Unlock();
		return;
	}

	const uint32_t nFlags = bPreState ? pPrediction->GetPreFlags() : PawnFlags(pLocal);
	const bool bOnGround = ( nFlags & FL_ONGROUND ) != 0;
	decision().root_flags=nFlags;
	decision().jump_held=(CmdButtons(pUserCmd)&IN_JUMP)!=0;
	for(const auto& step:GetCL_SubtickMove()->Read(pUserCmd))
		decision().jump_press|=(step.GetButton()&IN_JUMP)!=0&&step.m_bPressed.value_or(false);

	auto* pMovementServices = PawnMovement(pLocal);
	Ctx.m_Hull = SolaceMove::ReadHull( pLocal );
	if((Ctx.m_bAutoCrouch||Ctx.m_bStanceSearch)&&!CurrentHull(pLocal,Ctx.m_Hull)) {
        if(Ctx.m_bStanceSearch)++decision().stance.hull_unavailable;
        host().sample.reason="Native stance collision hull unavailable";Unlock();return;
    }
    auto& crouch=decision().crouch;crouch.enabled=Ctx.m_bAutoCrouch;
    crouch.root_duck=host().root.duck;crouch.root_height=Ctx.m_Hull.m_vecMaxs.m_z-Ctx.m_Hull.m_vecMins.m_z;
    decision().stance.enabled=Ctx.m_bStanceSearch;
    decision().stance.root_duck=host().root.duck;decision().stance.root_hull=Ctx.m_Hull.m_vecMaxs.m_z;
	Ctx.m_flSlope = SolaceMove::StandableNormal();
	Ctx.m_flGravity = SolaceMove::Gravity( pLocal );

	const float flAirWish = SolaceMove::Sane( GetCL_MoveVars()->AirMaxWishSpeed() , 30.0f );
	const float flAirAccelerate = SolaceMove::Sane( GetCL_MoveVars()->AirAccelerate() , 12.0f );
	const float flMaxSpeed = SolaceMove::Sane( pMovementServices->m_flMaxspeed() , 250.0f );
	const float flFriction = SolaceMove::Sane( pMovementServices->m_flSurfaceFriction() , 1.0f );

	Ctx.m_flWishCap = ( std::min )( flAirWish , flMaxSpeed );
	Ctx.m_flAccel = flAirAccelerate * 0.5f * flMaxSpeed * flFriction * 0.015625f;
	if(Ctx.m_bStationary||Ctx.m_bStanceSearch) {
		Ctx.m_AirResponse=ReadAirResponse(host().root);
		decision().stationary.response=Ctx.m_AirResponse;
		if(!Ctx.m_AirResponse.valid){host().sample.reason="Native stance acceleration fields unavailable";Unlock();return;}
		Ctx.m_flAccel=Ctx.m_AirResponse.acceleration*.5f;
		Ctx.m_flWishCap=Ctx.m_AirResponse.wishcap;
	}
	Ctx.m_flHalfGravity = Ctx.m_flGravity * 0.5f * 0.015625f;
	Ctx.m_flFallFloor = 1.3f * Ctx.m_flHalfGravity;
	Ctx.m_flMidHeight = ( Ctx.m_Hull.m_vecMins.m_z + Ctx.m_Hull.m_vecMaxs.m_z ) * 0.5f;
	Ctx.m_flReach = Ctx.m_Hull.m_flExtY + Ctx.m_Hull.m_flExtX + 4.0f + 1.0f;

	Ctx.m_flCameraYaw = CmdViewYaw( pUserCmd , CameraYaw() );
	if(Ctx.m_bLumia&&Settings::Debug::TextureBugLog) {
		auto& y=decision().yaw_intent;y.context=true;y.camera=Ctx.m_flCameraYaw;
		y.silent=Settings::Misc::TextureBugSilent;y.subtick=GetCL_MoveVars()->SubtickViewAngles();
	}
	Ctx.m_Base = CaptureMove( pUserCmd );
	m_FrameBase=Ctx.m_Base;
	if ( !pPrediction->GetPreCmdMove( pLocal , Ctx.m_flOpeningForward , Ctx.m_flOpeningLeft ) )
		Ctx.m_flOpeningForward = Ctx.m_flOpeningLeft = 0.0f;

	m_flCameraYaw = Ctx.m_flCameraYaw;
	m_flOpeningForward = Ctx.m_flOpeningForward;
	m_flOpeningLeft = Ctx.m_flOpeningLeft;

	// 0x1801fa40f: the result of the planned command ( the last one ): the fall stopped there is a hit
	if ( m_nPlannedCommand )
	{
		if ( *m_nPlannedCommand + 1 == nCommand )
		{
			const float flGap = static_cast<float>( m_flNormal[1] * Ctx.m_vecOrigin.m_y + m_flNormal[0] * Ctx.m_vecOrigin.m_x - m_flPlane );
			const bool bStopped = bOnGround ? !GroundBelow( Ctx , Ctx.m_vecOrigin , m_flNormal , 2.0f ) : Ctx.m_vecVelocity.m_z >= -Ctx.m_flFallFloor;

			if ( m_bPlannedCatch )
			{
				if ( bStopped )
				{
					++m_nHits;
					if ( Settings::Debug::TextureBugLog )
						DEV_LOG( "[texturebug] hit: vz %.1f -> %.2f at z %.3f, gap %.5f%s\n" , m_flLastVelocityZ , Ctx.m_vecVelocity.m_z , Ctx.m_vecOrigin.m_z ,
						         flGap , bOnGround ? ", standing on the seam" : "" );
					if(!Ctx.m_bLumia)Notify( "texture bugged" );
				}
				else if ( Settings::Debug::TextureBugLog )
				{
					DEV_LOG( "[texturebug] planned catch missed live: vz %.1f -> %.1f at z %.3f, gap %.5f (planned end gap %.5f)\n" , m_flLastVelocityZ ,
					         Ctx.m_vecVelocity.m_z , Ctx.m_vecOrigin.m_z , flGap , m_flPlannedGap );
				}
			}
			else if ( bStopped && !( -Ctx.m_flFallFloor <= m_flLastVelocityZ ) && flGap < 1.0f )
			{
				++m_nHits;
				if ( Settings::Debug::TextureBugLog )
					DEV_LOG( "[texturebug] hit (unplanned): vz %.1f -> %.2f at z %.3f, gap %.5f\n" , m_flLastVelocityZ , Ctx.m_vecVelocity.m_z , Ctx.m_vecOrigin.m_z , flGap );
				if(!Ctx.m_bLumia)Notify( "texture bugged" );
			}

			m_nPlannedCommand.reset();
			m_bPlannedCatch = false;
		}
		else if ( *m_nPlannedCommand + 1 < nCommand )
		{
			m_nPlannedCommand.reset();
			m_bPlannedCatch = false;
		}
	}

	m_flLastVelocityZ = Ctx.m_vecVelocity.m_z;

	// Every try is RunCommand of this command
	if ( !pPrediction->IsEnginePredicted() )
	{
		Unlock();
		return;
	}

    if(host().operation_failed||host().fault){Unlock();return;}

	// On the ground: standing on the seam keeps the input of the lock , else the lock goes
	if ( bOnGround )
	{
		host().sample.reason=decision().jump_held||decision().jump_press?
			"Texturebug awaiting airborne takeoff root":"Lumia is grounded outside a held seam";
		const Vector3& vecOrigin = Ctx.m_vecOrigin;
		const double flGap = m_flNormal[1] * vecOrigin.m_y + m_flNormal[0] * vecOrigin.m_x - m_flPlane;

		if ( m_bLocked && flGap <= 1.0 && !GroundBelow( Ctx , vecOrigin , m_flNormal , 2.0f ) && WallAbove( Ctx , vecOrigin , m_flNormal , m_flPlane ) )
		{
			if(!Ctx.m_bLumia) {
				m_nPlannedCommand.reset();
				WriteInput( Ctx , m_Input );
				if(pPrediction->Repredict( pController , pLocal , pUserCmd ))RecordPublished("Solace grounded seam");
				m_bActiveThisTick = true;return;
			}
			// Lumia also revalidates seam-standing continuations below.
		}
		else {Unlock();return;}
	}

	// The wall: the lock probed again ( a turn of more than 16 degrees looks for it again ) or the nearest of 16 probes
	bool bLockPath = false;
	float flNormal[2] = {};
	float flProbePlane = 0.0f;
	bool crouchPreviewAttempted=false;
	std::optional<Trial_t> crouchPreview;
	auto crouchContext=[&]() -> std::optional<Context_t> {
		if(!crouchPreviewAttempted) {
			crouchPreviewAttempted=true;Trial_t preview;
			if(LumiaCrouchPreview(Ctx,preview))crouchPreview=preview;
		}
		if(!crouchPreview)return {};
		auto next=Ctx;next.m_Hull=crouchPreview->m_Hull;next.m_vecOrigin=crouchPreview->m_vecOrigin;
		next.m_flMidHeight=(next.m_Hull.m_vecMins.m_z+next.m_Hull.m_vecMaxs.m_z)*.5f;
		return next;
	};
	auto probe=[&](const float dir[2],bool crouched=false) {
		if(crouched) {
			if(auto next=crouchContext()) {
				auto wall=ProbeWall(*next,next->m_vecOrigin,dir,next->m_flMidHeight,Ctx.m_flReach);
				if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
					wall=LumiaUpperWall(*next,next->m_vecOrigin,dir,Ctx.m_flReach);
				if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
					wall=LumiaLowerWall(*next,next->m_vecOrigin,dir,Ctx.m_flReach);
				if(wall.m_bFound)crouch.geometry=true;
				return wall;
			}
			return Wall_t{};
		}
		auto wall=ProbeWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flMidHeight,Ctx.m_flReach);
		if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
			wall=LumiaUpperWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flReach);
		if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
			wall=LumiaLowerWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flReach);
		return wall;
	};

	if ( m_bLocked )
	{
		const float Into[2] = { -m_flNormal[0] , -m_flNormal[1] };
		Wall_t Wall = probe(Into);

		if ( !Wall.m_bFound || Wall.m_flNormal[0] * m_flNormal[0] + Wall.m_flNormal[1] * m_flNormal[1] > 0.96f )
		{
			bLockPath = true;
			flNormal[0] = m_flNormal[0];
			flNormal[1] = m_flNormal[1];
			flProbePlane = Wall.m_bFound ? Wall.m_flPlane : static_cast<float>( m_flPlane );
		}
	}

	if ( !bLockPath )
	{
		bool bFound = false;
		float flNearest = TB_ACQUIRE_GAP;

		for(int stance=0;stance<(Ctx.m_bAutoCrouch?2:1)&&!bFound&&!host().operation_failed&&!host().fault;++stance)
		for ( int j = 0; j < 16; ++j )
		{
			if ( SolaceMove::TracesLeft() <= 0 )
				break;

			const float flAngle = static_cast<float>( j ) * 360.0f * 0.0625f * static_cast<float>( TB_PI / 180.0 );
			const float Dir[2] = { std::cos( flAngle ) , std::sin( flAngle ) };

			Wall_t Wall = probe(Dir,stance!=0);
			if ( !Wall.m_bFound )
				continue;

			const float flGap = Wall.m_flNormal[1] * Ctx.m_vecOrigin.m_y + Wall.m_flNormal[0] * Ctx.m_vecOrigin.m_x - Wall.m_flPlane;
			if ( flNearest >= flGap )
			{
				bFound = true;
				flNearest = flGap;
				flNormal[0] = Wall.m_flNormal[0];
				flNormal[1] = Wall.m_flNormal[1];
				flProbePlane = Wall.m_flPlane;
			}
		}

		if ( !bFound )
		{
			host().sample.reason="Solace found no nearby wall";decision().phase="Solace contact";
			if ( m_bLocked && Settings::Debug::TextureBugLog )
				DEV_LOG( "[texturebug] lock released: no wall at mid height at z %.2f\n" , Ctx.m_vecOrigin.m_z );

			Unlock();
			return;
		}
	}

	double flPlane = 0.0;
	bool bHullFace=HullPlane( Ctx , Ctx.m_vecOrigin , flNormal , flNormal[1] * Ctx.m_vecOrigin.m_y + flNormal[0] * Ctx.m_vecOrigin.m_x - flProbePlane , flPlane );
	if(!bHullFace&&Ctx.m_bLumia&&!host().operation_failed&&!host().fault) {
		VerticalContact upper;
		if(LumiaUpperContact(Ctx,Ctx.m_vecOrigin,flNormal,flNormal[1]*Ctx.m_vecOrigin.m_y+flNormal[0]*Ctx.m_vecOrigin.m_x-flProbePlane,upper)) {
			flPlane=upper.plane;bHullFace=true;decision().upper_acquired=true;
		}
	}
	if(!bHullFace&&Ctx.m_bAutoCrouch&&!host().operation_failed&&!host().fault) {
		if(auto next=crouchContext()) {
			const double estimate=flNormal[1]*next->m_vecOrigin.m_y+flNormal[0]*next->m_vecOrigin.m_x-flProbePlane;
			bHullFace=HullPlane(*next,next->m_vecOrigin,flNormal,estimate,flPlane);
			if(!bHullFace) {
				VerticalContact contact;
				if(LumiaUpperContact(*next,next->m_vecOrigin,flNormal,estimate,contact)){bHullFace=true;flPlane=contact.plane;}
			}
			crouch.geometry|=bHullFace;
		}
	}
	if ( !bHullFace )
	{
		host().sample.reason="Solace hull found no wall face";decision().phase="Solace contact";
		if ( m_bLocked && Settings::Debug::TextureBugLog )
			DEV_LOG( "[texturebug] lock released: the hull trace found no face along (%.3f %.3f) at z %.2f\n" , flNormal[0] , flNormal[1] , Ctx.m_vecOrigin.m_z );

		Unlock();
		return;
	}

	Ctx.m_flNormal[0] = flNormal[0];
	Ctx.m_flNormal[1] = flNormal[1];
	Ctx.m_flPlane = flPlane;
	Ctx.m_flGap = static_cast<double>( flNormal[1] * Ctx.m_vecOrigin.m_y + flNormal[0] * Ctx.m_vecOrigin.m_x ) - flPlane;
	decision().contact=true;decision().normal={flNormal[0],flNormal[1]};decision().gap=Ctx.m_flGap;decision().plane=flPlane;

	// Tangent: the side the hull moves along the wall ( the lock keeps its side under 20 u/s )
	Ctx.m_flPerp[0] = -flNormal[1];
	Ctx.m_flPerp[1] = flNormal[0];
	Ctx.m_flAlongSigned = Ctx.m_vecVelocity.m_y * flNormal[0] - flNormal[1] * Ctx.m_vecVelocity.m_x;

	const float flLimit = bLockPath ? 20.0f : 1.0f;
	float flTangentSign = std::fabs( Ctx.m_flAlongSigned ) < flLimit ? ( bLockPath ? m_flTangentSign : 0.0f ) : SolaceMove::Sign( Ctx.m_flAlongSigned );
    // botox 12-05: the push leans with the motion, never with a lock's older side (that brakes under 20 u/s along); was stance search only
    if(!Ctx.m_bStationary&&!Ctx.m_bReverseBrake&&std::fabs(Ctx.m_flAlongSigned)>.1f)
        flTangentSign=SolaceMove::Sign(Ctx.m_flAlongSigned);
	if ( flTangentSign == 0.0f )
	{
		const float flView = Ctx.m_flCameraYaw * static_cast<float>( TB_PI / 180.0 );
		flTangentSign = std::cos( flView ) * Ctx.m_flPerp[0] + std::sin( flView ) * Ctx.m_flPerp[1] >= 0.0f ? 1.0f : -1.0f;
	}

	Ctx.m_flTangent[0] = flTangentSign * Ctx.m_flPerp[0];
	Ctx.m_flTangent[1] = flTangentSign * Ctx.m_flPerp[1];

	// The reference yaw: the camera , the yaw of the lock
	float flReference = Ctx.m_flCameraYaw;
	if ( bLockPath && m_bLocked && (!Ctx.m_bLumia||!m_Input.m_bOriginal) && std::isfinite( m_Input.m_flYaw ) )
		flReference = m_Input.m_flYaw;

	Ctx.m_flReferenceYaw = flReference;
	if(Ctx.m_bLumia&&Settings::Debug::TextureBugLog) {
		auto& y=decision().yaw_intent;y.wall=true;y.normal={flNormal[0],flNormal[1]};y.reference=flReference;
		y.lock_reference=bLockPath&&m_bLocked&&!m_Input.m_bOriginal&&std::isfinite(m_Input.m_flYaw);
		y.view_tangent=std::fabs(Ctx.m_flAlongSigned)<flLimit&&(!bLockPath||m_flTangentSign==0);
		y.along=Ctx.m_flAlongSigned;y.opening_forward=Ctx.m_flOpeningForward;y.opening_left=Ctx.m_flOpeningLeft;
	}
	Ctx.m_Default.m_flYaw = SolaceMove::NormalizeYaw( flReference );
	Ctx.m_Default.m_flKey = 0.0f;

	Ctx.m_flFallVz = Ctx.m_vecVelocity.m_z - Ctx.m_flHalfGravity;
	Ctx.m_flInto = -( flNormal[1] * Ctx.m_vecVelocity.m_y + flNormal[0] * Ctx.m_vecVelocity.m_x );
	if(Ctx.m_bLumia&&Settings::Debug::TextureBugLog)decision().yaw_intent.into=Ctx.m_flInto;
	Ctx.m_flSpacing = normal_spacing(Ctx.m_vecOrigin.m_x,Ctx.m_vecOrigin.m_y,flNormal[0],flNormal[1]);
	Ctx.m_flHover = ( std::max )( Ctx.m_flSpacing , 0.00003 ) + TB_SKIN;
	Ctx.m_bFalling = -Ctx.m_flFallFloor > Ctx.m_flFallVz;

	if ( !bLockPath && Settings::Debug::TextureBugLog )
		DEV_LOG( "[texturebug] wall (%.4f %.4f): gap %.5f, hover target %.5f, float spacing %.6f, %.0f u/s along, vz %.1f\n" , flNormal[0] , flNormal[1] ,
		         Ctx.m_flGap , Ctx.m_flHover , Ctx.m_flSpacing , std::fabs( Ctx.m_flAlongSigned ) , Ctx.m_vecVelocity.m_z );

	m_flNormal[0] = flNormal[0];
	m_flNormal[1] = flNormal[1];
	m_flPlane = flPlane;
	m_flTangentSign = flTangentSign;

	// Away from the wall , moving off it fast , or about to land: no lock
	const float AwayOffset[2] = { flNormal[0] , flNormal[1] };
	if ( Ctx.m_flGap > 5.0 || ( Ctx.m_flGap > 1.0 && Ctx.m_flInto < -30.0f ) ||
	     ( !Ctx.m_bAutoCrouch && Ctx.m_flFallVz < 0.0f && GroundBelow( Ctx , Ctx.m_vecOrigin , AwayOffset ,
	                                                ( std::max )( ( Ctx.m_flFallVz - ( Ctx.m_flHalfGravity + Ctx.m_flHalfGravity ) ) * -2.0f * 0.015625f , 2.0f ) + 0.5f ) ) )
	{
		host().sample.reason="Solace moving away or approaching real ground";
		Unlock();
		return;
	}

	Input_t Input{};
	bool bPlanned = false;

	// Air stuck: held at the wall in the air
	if ( bAirStuck && Ctx.m_bFalling && Ctx.m_vecVelocity.m_z >= -Ctx.m_flFallFloor && Ctx.m_flGap < TB_SKIN && Ctx.m_flGap > -0.03125 )
	{
		if ( AirStuck( Ctx , Input ) )
		{
			m_nPlannedCommand.reset();
			m_bPlannedCatch = false;
			bPlanned = true;
		}
	}

	if ( !bPlanned )
	{
		if ( m_bAirStuck )
		{
			if ( Settings::Debug::TextureBugLog )
				DEV_LOG( "[airstuck] released after %d ticks at z %.3f (gap %.5f, vz %.1f)%s\n" , m_nAirTicks , Ctx.m_vecOrigin.m_z , Ctx.m_flGap ,
				         Ctx.m_vecVelocity.m_z , bAirStuck ? "" : " - Air Stuck off" );

			m_bAirStuck = false;
			m_nAirTicks = 0;
			m_nAirHeld = 0;
		}

		if(Ctx.m_bLumia){decision().search_started=true;LumiaSearch(Ctx);}
#if 0 // Archived standalone Solace search; Plan is still a Lumia seed helper.
		else {Plan( Ctx );Optimize( Ctx );}
#endif

        if(host().operation_failed||host().fault){Unlock();return;}

		if ( Ctx.m_bHave )
		{
			Input = Ctx.m_Plan;
		}
		else
		{
			Unlock();if(!Ctx.m_bLumia&&!host().operation_failed&&!host().fault)host().sample.reason="No native-validated Texturebug plan; input preserved";return;
		}

		m_nPlannedCommand = nCommand;
		m_flPlannedGap = Ctx.m_flPlanGap;
		m_bPlannedCatch = Ctx.m_bCatch;
		// Lumia freezes a target only after the next real root confirms support.
		// Do not let every new supported forecast move that established target.
		if(Ctx.m_bCatch&&(!Ctx.m_bLumia||!m_LumiaAnchor.valid))m_HoldGap=Ctx.m_flPlanGap;

		if ( Settings::Debug::TextureBugLog && ( Ctx.m_Timer.Ms() > 4.0 || Ctx.m_bTimeOut ) )
		{
			static ULONGLONG nNextLog = 0;
			if ( GetTickCount64() >= nNextLog )
			{
				nNextLog = GetTickCount64() + 1001;
				DEV_LOG( "[texturebug] slow command: %.2f ms, %d sims%s\n" , Ctx.m_Timer.Ms() , Ctx.m_nSims , Ctx.m_bTimeOut ? ", time budget reached" : "" );
			}
		}
	}

	PublishInput(Ctx,Input);
}

auto CTextureBug::PublishInput(Context_t& Ctx,const Input_t& Input) -> void
{
    if(Ctx.m_bStanceSearch&&!TimeLeft(Ctx)) {
        m_bActive=m_bActiveThisTick=false;host().sample.reason="Wallsurf publication allowance exhausted";
        Unlock();return;
    }
    if(Ctx.m_bStanceSearch&&m_LumiaRoute.count&&!LumiaTravelSafe(Ctx,m_LumiaRoute)) {
        ++decision().travel.rejected;host().operation_failed=true;host().sample.reason="Wallsurf selected route loses useful tangent travel";
        Unlock();return;
    }
	m_Input = Input;
	if(Ctx.m_bStanceSearch) {
		auto& stance=decision().stance;stance.selected=Input.m_bCrouch?1:Input.m_bStand?2:0;
		if(m_LumiaRoute.count) {const auto& s=m_LumiaRoute.states[0];stance.hull_valid=s.m_bHullValid;
			stance.predicted_duck=s.m_flDuck;stance.predicted_hull=s.m_flHullHeight;}
	}
	if(Ctx.m_bLumia&&Settings::Debug::TextureBugLog) {
		auto& y=decision().yaw_intent;y.selected=y.context=y.wall=true;y.original=Input.m_bOriginal;
        y.camera=Ctx.m_flCameraYaw;y.reference=Ctx.m_flReferenceYaw;y.normal={Ctx.m_flNormal[0],Ctx.m_flNormal[1]};
        y.silent=Settings::Misc::TextureBugSilent;y.subtick=GetCL_MoveVars()->SubtickViewAngles();
        y.opening_forward=Ctx.m_flOpeningForward;y.opening_left=Ctx.m_flOpeningLeft;
		y.target=Input.m_flYaw;y.key=Input.m_flKey;y.when=Input.m_flPhaseWhen;y.phase_yaw=Input.m_flPhaseYaw;
	}
	m_bActive = true;
	m_bLocked = true;

	WriteInput( Ctx , Input );
	decision().yaw=Input.m_flYaw;
	if(Ctx.m_bLumia)decision().when=Input.m_flPhaseWhen>0?Input.m_flPhaseWhen:0;
    const auto validatePublication=[&] {
        if(Ctx.m_bStanceSearch) {
            Trial_t published;published.m_bValid=true;
            published.m_vecOrigin={host().predicted.origin[0],host().predicted.origin[1],host().predicted.origin[2]};
            published.m_vecVelocity={host().predicted.velocity[0],host().predicted.velocity[1],host().predicted.velocity[2]};
            if(!LumiaTravelStep(Ctx,Ctx.m_vecOrigin,published)) {
                ++decision().travel.rejected;host().operation_failed=true;host().sample.reason="Wallsurf publication loses useful tangent travel";
                Unlock();return false;
            }
        }
        return !Ctx.m_bLumia||LumiaWitness();
    };
    bool witnessed=false;
    const bool dynamicHull=Ctx.m_bAutoCrouch||Ctx.m_bStanceSearch;
    const bool predicted=dynamicHull?
        GetCL_Prediction()->Simulate(Ctx.m_pController,Ctx.m_pPawn,Ctx.m_pCmd,1,[](int){return false;},[&](int){witnessed=validatePublication();return true;}):
        GetCL_Prediction()->Repredict(Ctx.m_pController,Ctx.m_pPawn,Ctx.m_pCmd);
    if(Ctx.m_bStanceSearch&&(!predicted||!witnessed)) {
        m_bActive=m_bActiveThisTick=false;Unlock();return;
    }
    if(predicted) {
        if(dynamicHull?witnessed:validatePublication()){
            RecordPublished(Ctx.m_bLumia?"Lumia published":"Solace published");
            if(Settings::Misc::TextureBugChatLog&&!Ctx.m_bStationary)
                m_HitInput=hit_input(GetCL_Command()->GetNumber(),capture_yaw(Ctx.m_pCmd));
        }
	}
	m_bActiveThisTick = true;
}

auto GetTextureBug() -> CTextureBug*
{
	return &g_CTextureBug;
}

}

namespace mori::movement::texturebug {
bool CTextureBug::ReplayCurrent(CUserCmd* pUserCmd){
 if(!pUserCmd||!m_nCommand||*m_nCommand!=host().sequence||!m_bActive||!m_bLocked||!m_bActiveThisTick)return false;
			MoveWrite_t Move{};
			Move.m_flCameraYaw = CmdViewYaw( pUserCmd , m_flCameraYaw );
			Move.m_flYaw = m_Input.m_flYaw;
			Move.m_flForward = 0.0f;
			Move.m_flLeft = m_Input.m_flKey;
			Move.m_flOpeningForward = m_flOpeningForward;
			Move.m_flOpeningLeft = m_flOpeningLeft;
			Move.m_bSilent = Settings::Misc::TextureBugSilent;
			SetStance(Move,m_Input);
			SetPhases(Move,m_Input);
			if(Settings::Misc::TextureBugType==lumia&&Settings::Debug::TextureBugLog) {
				auto& y=decision().yaw_intent;y.context=y.selected=y.rebuild=true;
				y.camera=Move.m_flCameraYaw;y.target=m_Input.m_flYaw;y.key=m_Input.m_flKey;y.original=m_Input.m_bOriginal;
				y.when=m_Input.m_flPhaseWhen;y.phase_yaw=m_Input.m_flPhaseYaw;y.silent=Move.m_bSilent;
				y.subtick=GetCL_MoveVars()->SubtickViewAngles();y.opening_forward=m_flOpeningForward;y.opening_left=m_flOpeningLeft;
				y.wall=true;y.normal={m_flNormal[0],m_flNormal[1]};
			}

			if(!m_Input.m_bOriginal){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));WriteMove(pUserCmd,base,Move);}
			else if(Settings::Misc::TextureBugType==lumia){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));RestoreMove(pUserCmd,base);}
 return !host().operation_failed&&!host().fault;
}
}

namespace mori::movement::texturebug {
void CTextureBug::CopySolverState(const CTextureBug& other){
 const auto state=[](auto& v){return std::tie(v.m_LumiaAnchor,v.m_LumiaRoute,v.m_LumiaCommand,v.m_LumiaLiveHeld,v.m_StationaryTicks,v.m_StationaryOrigin,v.m_ObservedCommand,v.m_bActiveThisTick,v.m_bHitThisTick,v.m_bStanceSearch,v.m_bReverseBrake,v.m_nCommand,v.m_bActive,v.m_bLocked,v.m_flNormal[0],v.m_flNormal[1],v.m_flPlane,v.m_flTangentSign,v.m_Input,v.m_HitInput,v.m_HoldGap,v.m_flCameraYaw,v.m_nPlannedCommand,v.m_flPlannedGap,v.m_bPlannedCatch,v.m_flLastVelocityZ,v.m_nHits,v.m_bAirStuck,v.m_flAirPush,v.m_flAirBrake,v.m_nAirTicks,v.m_nAirHeld,v.m_flAirZ,v.m_bAirHit,v.m_bAirNoPushLogged,v.m_flOpeningForward,v.m_flOpeningLeft,v.m_FrameBase);};
 state(*this)=state(other);
}
}
