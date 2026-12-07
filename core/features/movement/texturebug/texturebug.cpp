#include "texturebug.h"



#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <limits>
#include <tuple>
namespace movement::texturebug
{
using namespace source_move;






static TextureBug g_TextureBug{};

static constexpr double TB_PI = 3.141592653589793;
static constexpr double TB_HALF_PI = 1.570796326794897;
static constexpr double TB_SKIN = 0.02734375; // the reject skin: under it the hull holds at the face ( 7/256 )
static constexpr float TB_ACQUIRE_GAP = 4.0f;

static auto IsFinite( const Vector3& vecValue ) -> bool
{
	return std::isfinite( vecValue.m_x ) && std::isfinite( vecValue.m_y ) && std::isfinite( vecValue.m_z );
}

// A normal in the plane , near axis-aligned ones snapped to the axis
static auto NormalizeFlat( float& flX , float& flY ) -> void
{
	const float flLength = std::sqrt( flX * flX + flY * flY );
	flX /= flLength;
	flY /= flLength;

	if ( std::fabs( flX ) < 0.0001f )
	{
		flX = 0.0f;
		flY = HostMove::Sign( flY );
	}
	else if ( std::fabs( flY ) < 0.0001f )
	{
		flY = 0.0f;
		flX = HostMove::Sign( flX );
	}
}

auto TextureBug::Unlock() -> void
{
	m_bLocked = false;
	m_nPlannedCommand.reset();
	m_bPlannedCatch = false;
	m_HoldGap.reset();
	m_GapAnchor={};m_LostAnchor={};
	m_StationaryTicks=0;
	m_StationaryOrigin.reset();
	m_ObservedCommand.reset();
	m_Route={};m_RouteCommand=0;m_RouteLiveHeld=0;
    m_HitInput={};
}

auto TextureBug::Reset() -> void
{
	m_bActiveThisTick = false;
	m_bStanceSearch = false;
    m_bReverseBrake = false;
	m_bHitThisTick = false;
	m_nCommand.reset();
	m_bActive = false;
	Unlock();
}

auto TextureBug::Notify( const char* szWhat ) -> void
{
	m_bHitThisTick = true;

	if ( Settings::Misc::TextureBugChatLog )
	{
		NotifyHit( szWhat );
	}
}

// A wall in the direction at the height , by the small box: a vertical face the direction looks at ( dot 0.5 ).
// Plane: n . origin of the hull touching it , less 1/32
auto TextureBug::ProbeWall( const Context_t& Ctx , const Vector3& vecOrigin , const float Dir[2] , float flHeight , float flReach , float flBoxHeight ) -> Wall_t
{
	Wall_t Wall{};

	if ( !HostMove::TakeTrace() )
		return Wall;

	const Vector3 vecStart( vecOrigin.m_x , vecOrigin.m_y , vecOrigin.m_z + flHeight );
	const Vector3 vecEnd( vecStart.m_x + Dir[0] * flReach , vecStart.m_y + Dir[1] * flReach , vecStart.m_z );

	CGameTrace Trace{};
	auto vecMaxs = HostMove::PROBE_MAXS;
	vecMaxs.m_z = flBoxHeight;
	HostMove::Trace( vecStart , vecEnd , HostMove::PROBE_MINS , vecMaxs , Trace );

	if ( !HostMove::IsHit( Trace ) || std::fabs( Trace.vecNormal.m_z ) > 0.1f ||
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

// The plane of the face by the hull itself: a sweep from 1/8 off the origin to the face and 7/8 past the gap
auto TextureBug::HullPlane( const Context_t& Ctx , const Vector3& vecOrigin , const float Normal[2] , double flEstimate , double& flPlane , const HostMove::Hull_t* actualHull ) -> bool
{
	if ( !HostMove::TakeTrace() )
		return false;

	const float flLength = static_cast<float>( ( std::max )( 0.0 , flEstimate ) ) + 0.125f + 0.75f;
	const Vector3 vecStart( Normal[0] * 0.125f + vecOrigin.m_x , Normal[1] * 0.125f + vecOrigin.m_y , vecOrigin.m_z );
	const Vector3 vecEnd( vecStart.m_x - flLength * Normal[0] , vecStart.m_y - flLength * Normal[1] , vecOrigin.m_z );

	CGameTrace Trace{};
	const auto& hull=actualHull?*actualHull:Ctx.m_Hull;
	HostMove::Trace( vecStart , vecEnd , hull.m_vecMins , hull.m_vecMaxs , Trace );

	if ( !HostMove::IsHit( Trace ) || !( Trace.flFraction > 0.0f ) || Trace.vecNormal.m_x * Normal[0] + Trace.vecNormal.m_y * Normal[1] < 0.9f ||
	     std::fabs( Trace.vecNormal.m_z ) > 0.2f )
		return false;

	const double flY = ( vecEnd.m_y - vecStart.m_y ) * Trace.flFraction + vecStart.m_y;
	const double flX = ( vecEnd.m_x - vecStart.m_x ) * Trace.flFraction + vecStart.m_x;
	flPlane = Normal[1] * flY + Normal[0] * flX - 0.03125;
	return true;
}

// Ground the movement stands on under the hull moved by the offset , within the reach. True without traces left
auto TextureBug::GroundBelow( const Context_t& Ctx , const Vector3& vecPosition , const float Offset[2] , float flReach ) -> bool
{
	if ( !HostMove::TakeTrace() )
		return true;

	const Vector3 vecStart( Offset[0] + vecPosition.m_x , Offset[1] + vecPosition.m_y , vecPosition.m_z + 0.5f );
	const Vector3 vecEnd( vecStart.m_x , vecStart.m_y , vecStart.m_z - ( flReach + 0.5f ) );

	CGameTrace Trace{};
	HostMove::Trace( vecStart , vecEnd , Ctx.m_Hull.m_vecMins , Ctx.m_Hull.m_vecMaxs , Trace );

	if ( !HostMove::IsHit( Trace ) )
		return false;

	return Trace.vecNormal.m_z >= Ctx.m_flSlope;
}

// The wall goes on 16 above the position
auto TextureBug::WallAbove( const Context_t& Ctx , const Vector3& vecPosition , const float Normal[2] , double flPlane ) -> bool
{
	const float flGap = static_cast<float>( Normal[1] * vecPosition.m_y + Normal[0] * vecPosition.m_x - flPlane );
	const float flReach = std::fabs( Normal[0] ) * Ctx.m_Hull.m_flExtX + std::fabs( Normal[1] ) * Ctx.m_Hull.m_flExtY + flGap + 2.0f;
	const float Into[2] = { -Normal[0] , -Normal[1] };

	const Wall_t Wall = ProbeWall( Ctx , vecPosition , Into , 16.0f , flReach );
	return Wall.m_bFound && Wall.m_flNormal[0] * Normal[0] + Wall.m_flNormal[1] * Normal[1] > 0.9f;
}

// The input that changes the speed into the wall by the approach ( u/s , + into it ): the push along the
// normal turned toward the tangent until air acceleration gives just the approach , then the yaw of a side key for it
// nearest to the reference yaw
auto TextureBug::ApproachInput( const Context_t& Ctx , double flApproach ) const -> Input_t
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
	Input.m_flYaw = HostMove::NormalizeYaw( static_cast<float>( ( bLeft ? flLeft : flRight ) * 57.29577951308232 ) );
	Input.m_flKey = bLeft ? 1.0f : -1.0f;
	return Input;
}

// The air acceleration of one tick of the input
auto TextureBug::AirAccel( const Context_t& Ctx , const Input_t& Input , float& flX , float& flY ) const -> void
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

// The command as the player made it with the side key and yaw , forward 0
auto TextureBug::WriteInput( Context_t& Ctx , const Input_t& Input ) -> void
{
	if ( Input.m_bOriginal ) {
		RestoreMove(Ctx.m_pCmd,Ctx.m_Base);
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

// RunCommand of this command with the input from its start
auto TextureBug::RunTrial( Context_t& Ctx , const Input_t& Input ) -> Trial_t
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
            else Trial.m_bValid=false;
        }
		return true;
	} );
	if(!ok)Trial.m_bValid=false;
	if(ok)Ctx.m_Cache.add(key,Trial);
	return Trial;
}

auto TextureBug::EndGap( const Context_t& Ctx , const Trial_t& Trial ) const -> double
{
	const float flDot = Ctx.m_flNormal[1] * Trial.m_vecOrigin.m_y + Ctx.m_flNormal[0] * Trial.m_vecOrigin.m_x;
	return static_cast<double>( flDot ) - Ctx.m_flPlane;
}

// Catch ( the fall stopped in the air , or standing on no ground at the wall ) , landed , touch ( the hull ended
// more than 0.01 farther from the wall than the free move ) or free
auto TextureBug::Classify( const Context_t& Ctx , const Trial_t& Trial , const Input_t& Input ) -> uint8_t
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

auto TextureBug::TimeLeft( Context_t& Ctx ) -> bool
{
	const double budget=std::clamp(double(Settings::Misc::TextureBugSearchMs),.5,50.);
	const double time=Ctx.m_bRouteSeed?budget*.5:budget;
	const int sims=Ctx.m_bRouteSeed?48:ROUTE_TRIAL_CAP;
	const int steps=ROUTE_STEP_CAP;
	unsigned causes=0;
	if(Ctx.m_Timer.Ms()>=time)causes|=limit_time;
	if(Ctx.m_nSims>=sims)causes|=limit_trials;
	if(host().sample.steps>=steps)causes|=limit_steps;
	if(HostMove::TracesLeft()<1)causes|=limit_traces;
	if(host().operation_failed||host().fault)causes|=limit_fault;
	if(!causes)return true;
	RecordLimit(Ctx,causes);Ctx.m_bTimeOut=true;
	if(!Ctx.m_bRouteSeed) {
		decision().truncated|=(causes&~limit_fault)!=0;
		++decision().rejects[(causes&limit_fault)?7:6];
		decision().rejected=(causes&limit_fault)?"Native prediction fault":
			(causes&limit_time)?"Time allowance exhausted":(causes&limit_trials)?"Trial cap exhausted":
			(causes&limit_steps)?"Native-step cap exhausted":"Trace reserve exhausted";
	}
	return false;
}

auto TextureBug::Try( Context_t& Ctx , double flApproach , Input_t& Input , Trial_t& Trial ) -> uint8_t
{
	Input = ApproachInput( Ctx , flApproach );
	Trial = RunTrial( Ctx , Input );
	return Classify( Ctx , Trial , Input );
}

// The sweep of approaches through this tick ( the hull ends on a flat top: the seam ) and the
// tries of RunCommand over it
auto TextureBug::SeamSweep( Context_t& Ctx ) -> void
{
	const double flGap = Ctx.m_flGap;
	const double flSpacing = Ctx.m_flSpacing;

	if ( !TimeLeft( Ctx ) )
		return;

	const double flFall = static_cast<double>( Ctx.m_flFallVz ) * -0.015625;
	const double flLinear = ( std::min )( flFall * flGap / 40.0 , 0.25 );
	const double flTouch = ( std::min )( flGap + 0.03125 , 0.25 );
	const double flFar = ( std::max )( flTouch , flLinear );

	if ( flFar >= flSpacing * 0.75 && HostMove::TracesLeft() < 12 )
	{
		if ( Settings::Debug::TextureBugLog )
		{
			static ULONGLONG nNextLog = 0;
			if ( GetTickCount64() >= nNextLog )
			{
				nNextLog = GetTickCount64() + 1001;
				DEV_LOG( "[texturebug] seam scan skipped: the command's trace budget was spent by earlier assists (%d left)\n" , HostMove::TracesLeft() );
			}
		}
		return;
	}

	if ( flFar < flSpacing * 0.75 )
		return;

	// Approaches: fine ones up to the linear reach , the rest geometric up to the far one
	const int nBudget = ( std::min )( HostMove::TracesLeft() , 68 );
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

			if ( !HostMove::TakeTrace() )
				break;

			CGameTrace Trace{};
			HostMove::Trace( Ctx.m_vecOrigin , vecEnd , Ctx.m_Hull.m_vecMins , Ctx.m_Hull.m_vecMaxs , Trace );

			uint8_t nClass = 0;
			if ( HostMove::IsHit( Trace ) )
			{
				nClass = Trace.vecNormal.m_z >= 0.95f ? 2 : ( Trace.vecNormal.m_z >= Ctx.m_flSlope ? 3 : 1 );
			}

			const double flNewGap = static_cast<double>( Ctx.m_flNormal[1] * vecEnd.m_y + Ctx.m_flNormal[0] * vecEnd.m_x ) - Ctx.m_flPlane;

			SweepSample_t Sample{};
			Sample.m_flApproach = flApproach;
			Sample.m_flDistance = flGap - flNewGap;
			Sample.m_nClass = nClass;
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

	// One try of a sample , a catch becomes the plan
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

// The input of this command
auto TextureBug::Plan( Context_t& Ctx ) -> void
{
	decision().phase="Seed search";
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
		++decision().rejects[5];decision().rejected="Previous hold no longer catches";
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
			return;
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
}

auto TextureBug::OnCreateMove( CUserCmd* pUserCmd ) -> void
{
 SolveCommand(pUserCmd);
}
void TextureBug::SolveCommand(CUserCmd* pUserCmd,bool bStanceSearch,bool bReverseBrake)
{
 if(m_bStanceSearch!=bStanceSearch||m_bReverseBrake!=bReverseBrake)Reset();
 m_bStanceSearch=bStanceSearch;
 m_bReverseBrake=bReverseBrake;
 m_bActiveThisTick=false;m_bHitThisTick=false;

	if ( !pUserCmd )
	{
		Reset();
		return;
	}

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
		if ( m_bActive && m_bLocked )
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

			if(!m_Input.m_bOriginal){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));WriteMove(pUserCmd,base,Move);}
			else {auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));RestoreMove(pUserCmd,base);}
			if(m_Route.rise_assisted) {
				if(!pPrediction->Repredict(pController,pLocal,pUserCmd)||!WitnessPublished()) {
					host().operation_failed=true;host().sample.reason="AirStuck rise replay no longer matches its native witness";return;
				}
				RecordPublished("AirStuck rise replay verified");
			}
			m_bActiveThisTick = true;
            if(Settings::Misc::TextureBugChatLog&&!Settings::Misc::TextureBugAirStuck&&!host().fault&&!host().operation_failed)
                m_HitInput=hit_input(nCommand,capture_yaw(pUserCmd));
		}

		return;
	}

	m_bActive = false;
	HostMove::BeginCommand( nCommand );

	const bool bPreState = pPrediction->IsValid();
	const uint8_t nMoveType = bPreState ? pPrediction->GetPreActualMoveType() : static_cast<uint8_t>( PawnMoveType(pLocal) );

	// Ladder or noclip
	if ( nMoveType == MOVETYPE_LADDER || nMoveType == MOVETYPE_NOCLIP )
	{
		host().sample.reason="Texturebug requires walking movement";
		Unlock();
		return;
	}

	Context_t Ctx{};
	Ctx.m_bStationary=Settings::Misc::TextureBugAirStuck;
	Ctx.m_bAutoCrouch=!Ctx.m_bStationary&&!bStanceSearch&&Settings::Misc::TextureBugAutoCrouch;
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
	Ctx.m_Hull = HostMove::ReadHull( pLocal );
	if((Ctx.m_bAutoCrouch||Ctx.m_bStanceSearch)&&!CurrentHull(pLocal,Ctx.m_Hull)) {
        host().sample.reason="Native stance collision hull unavailable";Unlock();return;
    }
	Ctx.m_flSlope = HostMove::StandableNormal();
	Ctx.m_flGravity = HostMove::Gravity( pLocal );

	const float flAirWish = HostMove::Sane( GetCL_MoveVars()->AirMaxWishSpeed() , 30.0f );
	const float flAirAccelerate = HostMove::Sane( GetCL_MoveVars()->AirAccelerate() , 12.0f );
	const float flMaxSpeed = HostMove::Sane( pMovementServices->m_flMaxspeed() , 250.0f );
	const float flFriction = HostMove::Sane( pMovementServices->m_flSurfaceFriction() , 1.0f );

	Ctx.m_flWishCap = ( std::min )( flAirWish , flMaxSpeed );
	Ctx.m_flAccel = flAirAccelerate * 0.5f * flMaxSpeed * flFriction * 0.015625f;
	if(Ctx.m_bStationary||Ctx.m_bStanceSearch) {
		Ctx.m_AirResponse=ReadAirResponse(host().root);
		if(!Ctx.m_AirResponse.valid){host().sample.reason="Native stance acceleration fields unavailable";Unlock();return;}
		Ctx.m_flAccel=Ctx.m_AirResponse.acceleration*.5f;
		Ctx.m_flWishCap=Ctx.m_AirResponse.wishcap;
	}
	Ctx.m_flHalfGravity = Ctx.m_flGravity * 0.5f * 0.015625f;
	Ctx.m_flFallFloor = 1.3f * Ctx.m_flHalfGravity;
	Ctx.m_flMidHeight = ( Ctx.m_Hull.m_vecMins.m_z + Ctx.m_Hull.m_vecMaxs.m_z ) * 0.5f;
	Ctx.m_flReach = Ctx.m_Hull.m_flExtY + Ctx.m_Hull.m_flExtX + 4.0f + 1.0f;

	Ctx.m_flCameraYaw = CmdViewYaw( pUserCmd , CameraYaw() );
	Ctx.m_Base = CaptureMove( pUserCmd );
	m_FrameBase=Ctx.m_Base;
	if ( !pPrediction->GetPreCmdMove( pLocal , Ctx.m_flOpeningForward , Ctx.m_flOpeningLeft ) )
		Ctx.m_flOpeningForward = Ctx.m_flOpeningLeft = 0.0f;

	m_flCameraYaw = Ctx.m_flCameraYaw;
	m_flOpeningForward = Ctx.m_flOpeningForward;
	m_flOpeningLeft = Ctx.m_flOpeningLeft;

	// The result of the planned command ( the last one ): the fall stopped there is a hit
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
			"Texturebug awaiting airborne takeoff root":"Texturebug is grounded outside a held seam";
		const Vector3& vecOrigin = Ctx.m_vecOrigin;
		const double flGap = m_flNormal[1] * vecOrigin.m_y + m_flNormal[0] * vecOrigin.m_x - m_flPlane;

		if ( m_bLocked && flGap <= 1.0 && !GroundBelow( Ctx , vecOrigin , m_flNormal , 2.0f ) && WallAbove( Ctx , vecOrigin , m_flNormal , m_flPlane ) )
		{
			// The route search also revalidates seam-standing continuations below.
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
			if(CrouchPreview(Ctx,preview))crouchPreview=preview;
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
					wall=UpperWall(*next,next->m_vecOrigin,dir,Ctx.m_flReach);
				if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
					wall=LowerWall(*next,next->m_vecOrigin,dir,Ctx.m_flReach);
				return wall;
			}
			return Wall_t{};
		}
		auto wall=ProbeWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flMidHeight,Ctx.m_flReach);
		if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
			wall=UpperWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flReach);
		if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
			wall=LowerWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flReach);
		if(!wall.m_bFound&&!host().operation_failed&&!host().fault)
			wall=BelowWall(Ctx,Ctx.m_vecOrigin,dir,Ctx.m_flReach);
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
			if ( HostMove::TracesLeft() <= 0 )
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
			host().sample.reason="Texturebug found no nearby wall";decision().phase="Contact";
			if ( m_bLocked && Settings::Debug::TextureBugLog )
				DEV_LOG( "[texturebug] lock released: no wall at mid height at z %.2f\n" , Ctx.m_vecOrigin.m_z );

			Unlock();
			return;
		}
	}

	double flPlane = 0.0;
	bool bHullFace=HullPlane( Ctx , Ctx.m_vecOrigin , flNormal , flNormal[1] * Ctx.m_vecOrigin.m_y + flNormal[0] * Ctx.m_vecOrigin.m_x - flProbePlane , flPlane );
	if(!bHullFace&&!host().operation_failed&&!host().fault) {
		VerticalContact upper;
		if(UpperContact(Ctx,Ctx.m_vecOrigin,flNormal,flNormal[1]*Ctx.m_vecOrigin.m_y+flNormal[0]*Ctx.m_vecOrigin.m_x-flProbePlane,upper)) {
			flPlane=upper.plane;bHullFace=true;decision().upper_acquired=true;
		}
	}
	if(!bHullFace&&Ctx.m_bAutoCrouch&&!host().operation_failed&&!host().fault) {
		if(auto next=crouchContext()) {
			const double estimate=flNormal[1]*next->m_vecOrigin.m_y+flNormal[0]*next->m_vecOrigin.m_x-flProbePlane;
			bHullFace=HullPlane(*next,next->m_vecOrigin,flNormal,estimate,flPlane);
			if(!bHullFace) {
				VerticalContact contact;
				if(UpperContact(*next,next->m_vecOrigin,flNormal,estimate,contact)){bHullFace=true;flPlane=contact.plane;}
			}
		}
	}
	// botox 12-06: a face still under the feet (leg surf ahead of the crossing): the hull lowered by the same drop measures it
	if(!bHullFace&&!host().operation_failed&&!host().fault) {
		const float drop=BelowDrop(Ctx);
		if(drop>0.f) {
			const Vector3 lowered(Ctx.m_vecOrigin.m_x,Ctx.m_vecOrigin.m_y,Ctx.m_vecOrigin.m_z-drop);
			bHullFace=HullPlane(Ctx,lowered,flNormal,flNormal[1]*Ctx.m_vecOrigin.m_y+flNormal[0]*Ctx.m_vecOrigin.m_x-flProbePlane,flPlane);
			decision().below_acquired|=bHullFace;
		}
	}
	if ( !bHullFace )
	{
		host().sample.reason="Hull found no wall face";decision().phase="Contact";
		if ( m_bLocked && Settings::Debug::TextureBugLog )
			DEV_LOG( "[texturebug] lock released: the hull trace found no face along (%.3f %.3f) at z %.2f\n" , flNormal[0] , flNormal[1] , Ctx.m_vecOrigin.m_z );

		Unlock();
		return;
	}

	Ctx.m_flNormal[0] = flNormal[0];
	Ctx.m_flNormal[1] = flNormal[1];
	Ctx.m_flPlane = flPlane;
	Ctx.m_flGap = static_cast<double>( flNormal[1] * Ctx.m_vecOrigin.m_y + flNormal[0] * Ctx.m_vecOrigin.m_x ) - flPlane;
	decision().contact=true;decision().normal={flNormal[0],flNormal[1]};decision().gap=Ctx.m_flGap;

	// Tangent: the side the hull moves along the wall ( the lock keeps its side under 20 u/s )
	Ctx.m_flPerp[0] = -flNormal[1];
	Ctx.m_flPerp[1] = flNormal[0];
	Ctx.m_flAlongSigned = Ctx.m_vecVelocity.m_y * flNormal[0] - flNormal[1] * Ctx.m_vecVelocity.m_x;

	const float flLimit = bLockPath ? 20.0f : 1.0f;
	float flTangentSign = std::fabs( Ctx.m_flAlongSigned ) < flLimit ? ( bLockPath ? m_flTangentSign : 0.0f ) : HostMove::Sign( Ctx.m_flAlongSigned );
    // botox 12-05: the push leans with the motion, never with a lock's older side (that brakes under 20 u/s along); was stance search only
    if(!Ctx.m_bStationary&&!Ctx.m_bReverseBrake&&std::fabs(Ctx.m_flAlongSigned)>.1f)
        flTangentSign=HostMove::Sign(Ctx.m_flAlongSigned);
	if ( flTangentSign == 0.0f )
	{
		const float flView = Ctx.m_flCameraYaw * static_cast<float>( TB_PI / 180.0 );
		flTangentSign = std::cos( flView ) * Ctx.m_flPerp[0] + std::sin( flView ) * Ctx.m_flPerp[1] >= 0.0f ? 1.0f : -1.0f;
	}

	Ctx.m_flTangent[0] = flTangentSign * Ctx.m_flPerp[0];
	Ctx.m_flTangent[1] = flTangentSign * Ctx.m_flPerp[1];

	// The reference yaw: the camera , the yaw of the lock
	float flReference = Ctx.m_flCameraYaw;
	if ( bLockPath && m_bLocked && !m_Input.m_bOriginal && std::isfinite( m_Input.m_flYaw ) )
		flReference = m_Input.m_flYaw;

	Ctx.m_flReferenceYaw = flReference;
	Ctx.m_Default.m_flYaw = HostMove::NormalizeYaw( flReference );
	Ctx.m_Default.m_flKey = 0.0f;

	Ctx.m_flFallVz = Ctx.m_vecVelocity.m_z - Ctx.m_flHalfGravity;
	Ctx.m_flInto = -( flNormal[1] * Ctx.m_vecVelocity.m_y + flNormal[0] * Ctx.m_vecVelocity.m_x );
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
		host().sample.reason="Moving away or approaching real ground";
		Unlock();
		return;
	}

	Input_t Input{};

	RouteSearch(Ctx);

    if(host().operation_failed||host().fault){Unlock();return;}

	if ( Ctx.m_bHave )
	{
		Input = Ctx.m_Plan;
	}
	else
	{
		Unlock();return;
	}

	m_nPlannedCommand = nCommand;
	m_flPlannedGap = Ctx.m_flPlanGap;
	m_bPlannedCatch = Ctx.m_bCatch;
	// The route search freezes a target only after the next real root confirms support.
	// Do not let every new supported forecast move that established target.
	if(Ctx.m_bCatch&&!m_GapAnchor.valid)m_HoldGap=Ctx.m_flPlanGap;

	if ( Settings::Debug::TextureBugLog && ( Ctx.m_Timer.Ms() > 4.0 || Ctx.m_bTimeOut ) )
	{
		static ULONGLONG nNextLog = 0;
		if ( GetTickCount64() >= nNextLog )
		{
			nNextLog = GetTickCount64() + 1001;
			DEV_LOG( "[texturebug] slow command: %.2f ms, %d sims%s\n" , Ctx.m_Timer.Ms() , Ctx.m_nSims , Ctx.m_bTimeOut ? ", time budget reached" : "" );
		}
	}

	PublishInput(Ctx,Input);
}

auto TextureBug::PublishInput(Context_t& Ctx,const Input_t& Input) -> void
{
    if(Ctx.m_bStanceSearch&&!TimeLeft(Ctx)) {
        m_bActive=m_bActiveThisTick=false;host().sample.reason="Wallsurf publication allowance exhausted";
        Unlock();return;
    }
    if(Ctx.m_bStanceSearch&&m_Route.count&&!TravelSafe(Ctx,m_Route)) {
        host().operation_failed=true;host().sample.reason="Wallsurf selected route loses useful tangent travel";
        Unlock();return;
    }
	m_Input = Input;
	m_bActive = true;
	m_bLocked = true;

	WriteInput( Ctx , Input );
	decision().yaw=Input.m_flYaw;
	decision().when=Input.m_flPhaseWhen>0?Input.m_flPhaseWhen:0;
    const auto validatePublication=[&] {
        if(Ctx.m_bStanceSearch) {
            Trial_t published;published.m_bValid=true;
            published.m_vecOrigin={host().predicted.origin[0],host().predicted.origin[1],host().predicted.origin[2]};
            published.m_vecVelocity={host().predicted.velocity[0],host().predicted.velocity[1],host().predicted.velocity[2]};
            if(!TravelStep(Ctx,Ctx.m_vecOrigin,published)) {
                host().operation_failed=true;host().sample.reason="Wallsurf publication loses useful tangent travel";
                Unlock();return false;
            }
        }
        return WitnessPublished();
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
            RecordPublished("Route published");
            if(Settings::Misc::TextureBugChatLog&&!Ctx.m_bStationary)
                m_HitInput=hit_input(GetCL_Command()->GetNumber(),capture_yaw(Ctx.m_pCmd));
        }
	}
	m_bActiveThisTick = true;
}

auto GetTextureBug() -> TextureBug*
{
	return &g_TextureBug;
}

}

namespace movement::texturebug {
bool TextureBug::ReplayCurrent(CUserCmd* pUserCmd){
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

			if(!m_Input.m_bOriginal){auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));WriteMove(pUserCmd,base,Move);}
			else {auto base=m_FrameBase;refresh_unowned(base,CaptureMove(pUserCmd));RestoreMove(pUserCmd,base);}
 return !host().operation_failed&&!host().fault;
}
}

namespace movement::texturebug {
void TextureBug::CopySolverState(const TextureBug& other){
 const auto state=[](auto& v){return std::tie(v.m_GapAnchor,v.m_Route,v.m_RouteCommand,v.m_RouteLiveHeld,v.m_StationaryTicks,v.m_StationaryOrigin,v.m_ObservedCommand,v.m_bActiveThisTick,v.m_bHitThisTick,v.m_bStanceSearch,v.m_bReverseBrake,v.m_nCommand,v.m_bActive,v.m_bLocked,v.m_flNormal[0],v.m_flNormal[1],v.m_flPlane,v.m_flTangentSign,v.m_Input,v.m_HitInput,v.m_HoldGap,v.m_flCameraYaw,v.m_nPlannedCommand,v.m_flPlannedGap,v.m_bPlannedCatch,v.m_flLastVelocityZ,v.m_nHits,v.m_flOpeningForward,v.m_flOpeningLeft,v.m_FrameBase);};
 state(*this)=state(other);
}
}
