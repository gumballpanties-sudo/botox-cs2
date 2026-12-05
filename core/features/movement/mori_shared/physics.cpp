// Readable Luxeware movement reference; numerical operation order retained.
#include "physics.h"

#include <cmath>
#include <cstring>

// Their movement ( luxeware dump , RVAs of 0x2053f220000 ). Kept to their order of float operations: the results have to
// match the machine code bit for bit ( LuxeSimTest checks it on the same bytes )
namespace mori::movement::shared::physics
{
	static constexpr float INT_RANGE = 2147483648.0f;
	static constexpr float SNAP_FRAC = 131072.0f; // x + 2^17 - 2^17: x on the 1/64 grid
	static constexpr float SNAP_POS = 196608.0f;

	static auto Bits( float flValue ) -> uint32_t
	{
		uint32_t nBits;
		std::memcpy( &nBits , &flValue , 4 );
		return nBits;
	}

	static auto Finite( float flValue ) -> bool
	{
		return ( Bits( flValue ) & 0x7F800000 ) != 0x7F800000;
	}

	static auto Neg( float flValue ) -> float
	{
		const uint32_t nBits = Bits( flValue ) ^ 0x80000000;
		float flOut;
		std::memcpy( &flOut , &nBits , 4 );
		return flOut;
	}

	// minss / maxss: the second operand when unordered
	static auto MinSS( float A , float B ) -> float { return A < B ? A : B; }
	static auto MaxSS( float A , float B ) -> float { return A > B ? A : B; }

	// What the decompiler shows as fminf / fmaxf are minss / maxss here
	static auto FMin( float A , float B ) -> float { return MinSS( A , B ); }
	static auto FMax( float A , float B ) -> float { return MaxSS( A , B ); }

	static auto Sqrt( float flValue ) -> float { return std::sqrt( flValue ); }

	static auto Length( const Vec_t& V ) -> float
	{
		return Sqrt( ( V.y * V.y + V.z * V.z ) + V.x * V.x );
	}

	static auto Length2D( float X , float Y ) -> float
	{
		return Sqrt( X * X + Y * Y );
	}

	static auto ToInt( float flValue , int32_t nFail ) -> int32_t
	{
		if ( !Finite( flValue ) || !( flValue < INT_RANGE ) || !( -INT_RANGE <= flValue ) )
			return nFail;

		return static_cast<int32_t>( flValue );
	}

	static auto HullOf( MoveVars_t* pMv , const State_t* pState ) -> const Hull_t*
	{
		return pState->ducked ? &pMv->hullDuck : &pMv->hullStand;
	}

	auto TickNorm( int32_t nTick , float flFrac ) -> Tick_t
	{
		if ( !( flFrac < 0.0f ) && !( flFrac >= 1.0f ) )
			return { nTick , flFrac };

		float flInt = 0.0f;
		float flPart = std::modff( flFrac , &flInt );
		if ( 0.0f > flPart )
		{
			flPart = flPart + 1.0f;
			if ( 1.0f > flPart )
				flInt = flInt + -1.0f;
			else
				flPart = 0.0f;
		}

		int32_t nInt = 0;
		if ( flInt >= -INT_RANGE && INT_RANGE > flInt )
			nInt = static_cast<int32_t>( flInt );

		Tick_t Result = TickNorm( nInt , flPart );
		Result.tick += nTick;
		return Result;
	}

	auto TickSub( Tick_t A , Tick_t B ) -> Tick_t
	{
		int32_t nTick = A.tick - B.tick;
		float flFrac = A.frac - B.frac;
		if ( 0.0f > flFrac )
		{
			flFrac = flFrac + 1.0f;
			if ( 1.0f > flFrac )
				return TickNorm( nTick - 1 , flFrac );

			flFrac = 0.0f;
		}

		return TickNorm( nTick , flFrac );
	}

	auto TickCmp( Tick_t A , Tick_t B ) -> int
	{
		if ( A.tick == B.tick )
		{
			if ( B.frac > A.frac )
				return -1;

			return A.frac > B.frac ? 1 : 0;
		}

		return A.tick < B.tick ? -1 : 1;
	}

	auto TimeToTick( float flTime ) -> Tick_t
	{
		const float flRem = std::remainderf( flTime , 0.015625f );
		const float flTicks = ( flTime - flRem ) * 64.0f + 0.5f;
		int32_t nTick = static_cast<int32_t>( 0x80000000 );
		if ( Finite( flTicks ) && !( flTicks >= INT_RANGE ) && -INT_RANGE <= flTicks )
			nTick = static_cast<int32_t>( flTicks );

		return TickNorm( nTick , flRem * 64.0f );
	}

	// Ticks from a tick and a fraction , the fraction put on the 1/64 grid
	static auto SnapTick( int32_t nTick , float flFrac ) -> Tick_t
	{
		return TickNorm( nTick , ( flFrac + SNAP_FRAC ) - SNAP_FRAC );
	}

	static auto TickSeconds( Tick_t T ) -> float
	{
		return static_cast<float>( T.tick ) * 0.015625f + T.frac * 0.015625f;
	}

	auto Quantize( const Coder_t* pCoder , float flValue ) -> float
	{
		if ( !pCoder->valid )
			return flValue;

		const float flLow = pCoder->low;
		float flClamped;
		if ( flLow <= flValue )
			flClamped = FMin( pCoder->high , flValue );
		else
			flClamped = flLow;

		if ( pCoder->flags & 1 )
			return flClamped;

		if ( !( flLow <= flClamped ) )
			return pCoder->low;

		const float flHigh = pCoder->high;
		if ( flClamped > flHigh )
			return flHigh;

		// Exact values the encoder keeps ( low , high , zero )
		const uint32_t nSpecial = pCoder->bits >> 4;
		const float Special[3] = { flLow , flHigh , 0.0f };
		for ( int i = 0; i < 3; ++i )
		{
			if ( ( nSpecial >> i ) & 1 )
			{
				if ( flClamped == Special[i] )
					return Special[i];
			}
		}

		const double flScaled = static_cast<double>( flClamped - flLow ) * pCoder->scale + 0.5;
		// cvttsd2si to 64 bits , the low 32 of it unsigned ( 0 when out of range )
		int64_t nSteps = 0;
		if ( std::isfinite( flScaled ) && !( flScaled >= 9.223372036854776e18 ) && -9.223372036854776e18 <= flScaled )
			nSteps = static_cast<int64_t>( flScaled );

		const float flResult = static_cast<float>( static_cast<double>( flHigh - flLow ) * ( static_cast<double>( static_cast<uint32_t>( nSteps ) ) * pCoder->inv ) +
		                                           static_cast<double>( flLow ) );
		if ( flHigh > flResult )
			return flResult;

		return flHigh;
	}

	auto Normalize( Vec_t* pOut , const Vec_t* pIn ) -> Vec_t*
	{
		const float flLength = Sqrt( ( pIn->y * pIn->y + pIn->z * pIn->z ) + pIn->x * pIn->x );
		if ( flLength == 0.0f )
		{
			*pOut = {};
			return pOut;
		}

		if ( flLength < 9.9999998e-18f || flLength > 9.9999998e16f )
		{
			const double X = pIn->x , Y = pIn->y , Z = pIn->z;
			const double flLong = std::sqrt( X * X + Y * Y + Z * Z );
			pOut->x = static_cast<float>( X / flLong );
			pOut->y = static_cast<float>( Y / flLong );
			pOut->z = static_cast<float>( Z / flLong );
			return pOut;
		}

		const float flInv = 1.0f / flLength;
		const float flY = pIn->y * flInv;
		pOut->x = pIn->x * flInv;
		const float flZ = pIn->z * flInv;
		pOut->y = flY;
		pOut->z = flZ;
		return pOut;
	}

	auto Normalize2D( Vec_t* pVec ) -> float
	{
		pVec->z = 0.0f;
		const Vec_t In = *pVec;
		Vec_t Out{};
		Normalize( &Out , &In );
		*pVec = Out;
		return Sqrt( ( In.y * In.y + In.z * In.z ) + In.x * In.x );
	}

	auto AngleVectors( TraceCtx_t* pCtx , float flPitch , float flYaw , float flRoll , Vec_t* pForward , Vec_t* pRight ) -> void
	{
		const float flPitchRad = flPitch * 0.017453292f;
		const float flYawRad = flYaw * 0.017453292f;
		const float flRollRad = flRoll * 0.017453292f;

		float SP , CP , SY , CY , SR , CR;
		if ( pCtx->sincos )
		{
			pCtx->sincos( flPitchRad , &SP , &CP );
			pCtx->sincos( flYawRad , &SY , &CY );
			pCtx->sincos( flRollRad , &SR , &CR );
		}
		else
		{
			SP = std::sin( flPitchRad );
			CP = std::cos( flPitchRad );
			SY = std::sin( flYawRad );
			CY = std::cos( flYawRad );
			SR = std::sin( flRollRad );
			CR = std::cos( flRollRad );
		}

		pForward->x = CY * CP;
		pForward->y = SY * CP;
		pForward->z = Neg( SP );
		pRight->x = ( SR * SP ) * CY - CR * SY;
		pRight->y = ( SR * SP ) * SY + CR * CY;
		pRight->z = SR * CP;
	}

	auto CheckVelocity( State_t* pState , float flMaxVelocity ) -> void
	{
		float* Origin[3] = { &pState->origin.x , &pState->origin.y , &pState->origin.z };
		for ( float* pValue : Origin )
		{
			if ( !Finite( *pValue ) )
				*pValue = 0.0f;
		}

		const float flMin = -flMaxVelocity;
		float* Velocity[3] = { &pState->velocity.x , &pState->velocity.y , &pState->velocity.z };
		for ( float* pValue : Velocity )
		{
			float flValue = *pValue;
			if ( !Finite( flValue ) )
			{
				*pValue = 0.0f;
				flValue = 0.0f;
			}

			const float flLow = flMin <= flValue ? flValue : flMin;
			*pValue = flValue <= flMaxVelocity ? flLow : flMaxVelocity;
		}
	}

	static auto ValidTrace( const Trace_t& Trace ) -> bool
	{
		return Finite( Trace.end.x ) && Finite( Trace.end.y ) && Finite( Trace.end.z ) && Finite( Trace.normal.x ) && Finite( Trace.normal.y ) &&
		       Finite( Trace.normal.z ) && Finite( Trace.fraction ) && !( Trace.fraction < 0.0f ) && !( Trace.fraction > 1.0f );
	}

	static auto ClearTrace( Trace_t* pOut ) -> void
	{
		std::memset( pOut , 0 , sizeof( Trace_t ) );
		pOut->fraction = 1.0f;
		pOut->f64 = -1;
	}

	auto TraceHull( TraceCtx_t* pCtx , const Vec_t* pStart , const Vec_t* pEnd , const Hull_t* pHull , Trace_t* pOut , StepInfo_t* pInfo ) -> bool
	{
		if ( pCtx->abort || !pCtx->trace )
			return false;

		++pCtx->traces;
		if ( pInfo )
			++pInfo->traces;

		ClearTrace( pOut );
		if ( !pCtx->trace( pCtx->user , pStart , pEnd , pHull , pOut , &pCtx->friction ) || !ValidTrace( *pOut ) )
		{
			pCtx->abort = 1;
			return false;
		}

		return true;
	}

	// 0xb00290: the ground under the four quadrants of the hull ( TryTouchGroundInQuadrants ) , the end and fraction of the
	// trace kept as they were
	static auto TraceQuadrants( TraceCtx_t* pCtx , const Vec_t* pStart , const Vec_t* pEnd , const Hull_t* pHull , float flStandable , Trace_t* pTrace ,
	                            StepInfo_t* pInfo ) -> void
	{
		const Vec_t vecEnd = pTrace->end;
		const float flFraction = pTrace->fraction;

		const Vec_t& Mins = pHull->mins;
		const Vec_t& Maxs = pHull->maxs;
		const Hull_t Quadrants[4] = {
			{ { Mins.x , Mins.y , Mins.z } , { MinSS( Maxs.x , 0.0f ) , MinSS( Maxs.y , 0.0f ) , Maxs.z } } ,
			{ { MaxSS( Mins.x , 0.0f ) , MaxSS( Mins.y , 0.0f ) , Mins.z } , { Maxs.x , Maxs.y , Maxs.z } } ,
			{ { Mins.x , MaxSS( Mins.y , 0.0f ) , Mins.z } , { MinSS( Maxs.x , 0.0f ) , Maxs.y , Maxs.z } } ,
			{ { MaxSS( Mins.x , 0.0f ) , Mins.y , Mins.z } , { Maxs.x , MinSS( Maxs.y , 0.0f ) , Maxs.z } } ,
		};

		for ( const Hull_t& Quadrant : Quadrants )
		{
			const Vec_t vecStart = *pStart;
			const Vec_t vecTo = *pEnd;
			if ( pCtx->abort || !pCtx->trace )
				break;

			++pCtx->traces;
			if ( pInfo )
				++pInfo->traces;

			ClearTrace( pTrace );
			if ( !pCtx->trace( pCtx->user , &vecStart , &vecTo , &Quadrant , pTrace , &pCtx->friction ) || !ValidTrace( *pTrace ) )
			{
				pCtx->abort = 1;
				break;
			}

			if ( pTrace->entity && !( pTrace->normal.z < flStandable ) )
				break;
		}

		pTrace->end = vecEnd;
		pTrace->fraction = flFraction;
	}

	// 0xb008c0: how far the origin moves when the hull changes
	static auto DuckOffset( MoveVars_t* pMv , bool bOnGround ) -> Vec_t
	{
		const Hull_t& Stand = pMv->hullStand;
		const Hull_t& Duck = pMv->hullDuck;
		if ( bOnGround )
			return { Stand.mins.x - Duck.mins.x , Stand.mins.y - Duck.mins.y , Stand.mins.z - Duck.mins.z };

		return { ( ( Stand.maxs.x - Stand.mins.x ) - ( Duck.maxs.x - Duck.mins.x ) ) * 0.5f ,
		         ( ( Stand.maxs.y - Stand.mins.y ) - ( Duck.maxs.y - Duck.mins.y ) ) * 0.5f ,
		         ( ( Stand.maxs.z - Stand.mins.z ) - ( Duck.maxs.z - Duck.mins.z ) ) * 0.5f };
	}

	// 0xb009d0
	static auto CanUnduck( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , StepInfo_t* pInfo ) -> bool
	{
		if ( pState->duckOverride )
			return false;

		Trace_t Trace{};
		const Vec_t Offset = DuckOffset( pMv , pState->ground != 0 );
		const Vec_t vecStart = pState->origin;
		const Vec_t vecEnd = { vecStart.x - Offset.x , vecStart.y - Offset.y , vecStart.z - Offset.z };
		return TraceHull( pCtx , &vecStart , &vecEnd , &pMv->hullStand , &Trace , pInfo ) && !Trace.startsolid && Trace.fraction == 1.0f;
	}

	// 0xb00b00
	static auto FinishUnduck( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , StepInfo_t* pInfo ) -> bool
	{
		const Vec_t Offset = DuckOffset( pMv , pState->ground != 0 );
		pState->origin.x = pState->origin.x - Offset.x;
		pState->origin.y = pState->origin.y - Offset.y;
		pState->origin.z = pState->origin.z - Offset.z;
		pState->flags &= ~2u;
		pState->ducked = 0;
		pState->ducking = 0;
		const bool bResult = Categorize( pCtx , pMv , pState , pMd , false , pInfo );
		pState->duckAmount = 0.0f;
		if ( pInfo )
			pInfo->unducked = 1;

		return bResult;
	}

	// 0xb005f0: the ground under the player ( 2 units down in the air , the step size on the ground or when asked )
	auto Categorize( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , bool bForce , StepInfo_t* pInfo ) -> bool
	{
		pState->surfaceFriction = 1.0f;
		if ( pState->velocity.z > 140.0f )
		{
			pState->flags &= ~1u;
			pState->ground = 0;
			return false;
		}

		float flDown;
		bool bSnap;
		if ( pState->ground || bForce )
		{
			flDown = pMv->stepsize;
			bSnap = true;
		}
		else
		{
			flDown = 2.0f;
			bSnap = false;
		}

		const Vec_t vecOrigin = pState->origin;
		const float flLow = vecOrigin.z - flDown;
		const Hull_t* pHull = HullOf( pMv , pState );

		Hull_t Hull = *pHull;
		Hull.maxs.z = pHull->maxs.z + -4.0f;
		const Vec_t vecStart = { vecOrigin.x , vecOrigin.y , vecOrigin.z + 4.0f };
		const Vec_t vecEnd = { vecOrigin.x , vecOrigin.y , flLow };

		Trace_t Trace{};
		if ( !TraceHull( pCtx , &vecStart , &vecEnd , &Hull , &Trace , pInfo ) )
			return false;

		uint64_t nEntity = Trace.entity;
		uint8_t bStartSolid = Trace.startsolid;
		float flNormalZ = Trace.normal.z;
		if ( !Trace.entity || Trace.startsolid || Trace.normal.z < pMv->standable )
		{
			if ( Trace.fraction == 1.0f && !Trace.startsolid && !Trace.entity )
			{
				pState->flags &= ~1u;
				pState->ground = 0;
				if ( pState->velocity.z > 0.0f )
					pState->surfaceFriction = 0.25f;

				return false;
			}

			const Vec_t vecFrom = pState->origin;
			const Vec_t vecTo = { vecOrigin.x , vecOrigin.y , flLow };
			TraceQuadrants( pCtx , &vecFrom , &vecTo , HullOf( pMv , pState ) , pMv->standable , &Trace , pInfo );
			nEntity = Trace.entity;
			bStartSolid = Trace.startsolid;
			flNormalZ = Trace.normal.z;
		}

		if ( nEntity && !bStartSolid && flNormalZ >= pMv->standable )
		{
			pState->flags |= 1u;
			pState->ground = nEntity;
			pState->surfaceFriction = FMin( pCtx->friction * 1.25f , 1.0f );
			pMd->accel2.z = 0.0f;
			pMd->accel.z = 0.0f;
			pState->velocity.z = 0.0f;
			if ( bSnap && Trace.fraction > 0.0f && Trace.fraction < 1.0f )
				pState->origin = Trace.end;

			return false;
		}

		pState->flags &= ~1u;
		pState->ground = 0;
		if ( pState->velocity.z > 0.0f )
			pState->surfaceFriction = 0.25f;

		return false;
	}

	// 0xb00bd0: the duck of the step
	auto Duck( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool
	{
		const uint64_t nGround = pState->ground;
		const float flTime = static_cast<float>( pStep->tick ) * 0.015625f + pStep->end * 0.015625f;
		const bool bCanDuck = pState->duckSpeed >= 1.5f && ( ( pState->flags & 2 ) != 0 || flTime >= pState->lastDuckTime + pMv->timebetweenducks );
		const uint8_t bUntilGround = pState->duckUntilGround;
		const bool bWantDuck = ( bUntilGround && !nGround ) || pState->duckOverride || ( ( pStep->held & 4 ) != 0 && bCanDuck );

		if ( bUntilGround )
		{
			if ( pState->flags & 2 )
			{
				if ( nGround )
				{
					pState->duckUntilGround = 0;
					if ( CanUnduck( pCtx , pMv , pState , pInfo ) )
						FinishUnduck( pCtx , pMv , pState , pMd , pInfo );
				}
				else if ( pState->velocity.z <= 0.0f )
				{
					return false;
				}
			}
			else
			{
				pState->duckUntilGround = 0;
			}

			return pCtx->abort == 0;
		}

		// The duck speed recovers 3 a second toward 8 ( 6 a second when moved away from where it was last full )
		const float flDuckSpeed = pState->duckSpeed;
		const float flRecover = pMd->dt * 3.0f;
		float flSpeed;
		if ( 8.0f - flDuckSpeed <= flRecover )
			flSpeed = Neg( flRecover ) <= 8.0f - flDuckSpeed ? 8.0f : flDuckSpeed - flRecover;
		else
			flSpeed = flDuckSpeed + flRecover;

		const float flX = pState->origin.x;
		const float flY = pState->origin.y;
		pState->duckSpeed = flSpeed;
		float flNewSpeed;
		if ( flSpeed >= 8.0f )
		{
			pState->lastFullCrouchPos[1] = flY;
			flNewSpeed = flSpeed;
			pState->lastFullCrouchPos[0] = flX;
		}
		else
		{
			const float flDx = pState->lastFullCrouchPos[0] - flX;
			const float flDy = pState->lastFullCrouchPos[1] - flY;
			flNewSpeed = flSpeed;
			if ( pState->duckAmount <= 0.0f || pState->duckAmount >= 1.0f )
			{
				if ( flDy * flDy + flDx * flDx > 4096.0f )
				{
					const float flFast = pMd->dt * 6.0f;
					if ( 8.0f - flSpeed <= flFast )
					{
						if ( Neg( flFast ) <= 8.0f - flSpeed )
							flNewSpeed = 8.0f;
						else
							flNewSpeed = flSpeed - flFast;
					}
					else
					{
						flNewSpeed = flFast + flSpeed;
					}

					pState->duckSpeed = flNewSpeed;
				}
			}
		}

		const float flAmount = pState->duckAmount;
		if ( bWantDuck )
		{
			if ( flAmount < 1.0f )
				pState->ducking = 1;

			if ( pState->ducking )
			{
				const float flStep = ( flNewSpeed * 0.80000001f ) * pMd->dt;
				float flNew;
				if ( 1.0f - flAmount <= flStep )
					flNew = Neg( flStep ) <= 1.0f - flAmount ? 1.0f : flAmount - flStep;
				else
					flNew = flAmount + flStep;

				pState->duckAmount = flNew;
				if ( flNew >= 1.0f || !nGround )
				{
					const Vec_t Offset = DuckOffset( pMv , nGround != 0 );
					pState->origin.x = Offset.x + pState->origin.x;
					pState->origin.y = Offset.y + pState->origin.y;
					pState->origin.z = Offset.z + pState->origin.z;
					pState->flags |= 2u;
					pState->lastDuckTime = flTime;
					pState->ducked = 1;
					pState->ducking = 0;
					Categorize( pCtx , pMv , pState , pMd , false , pInfo );
					pState->duckAmount = 1.0f;
					if ( pInfo )
						pInfo->duckChanged = 1;
				}
			}
		}
		else
		{
			if ( flAmount > 0.0f )
				pState->ducking = 1;

			if ( pState->ducking )
			{
				if ( CanUnduck( pCtx , pMv , pState , pInfo ) )
				{
					const float flOld = pState->duckAmount;
					const float flStep = FMax( pState->duckSpeed , 1.5f ) * pMd->dt;
					float flNew;
					if ( 0.0f - flOld <= flStep )
						flNew = Neg( flStep ) <= 0.0f - flOld ? 0.0f : flOld - flStep;
					else
						flNew = flStep + flOld;

					pState->ducked = 0;
					pState->duckAmount = flNew;
					if ( flNew <= 0.0f || !nGround )
						FinishUnduck( pCtx , pMv , pState , pMd , pInfo );

					if ( pState->duckAmount <= 0.75f )
						pState->flags &= ~2u;
				}
				else
				{
					pState->flags |= 2u;
					pState->duckAmount = 1.0f;
					pState->ducked = 1;
					pState->ducking = 0;
				}
			}
		}

		if ( !pMd->duckSlowed && ( ( pStep->held & 4 ) != 0 || pState->ducking || ( pState->flags & 2 ) != 0 ) )
		{
			const float flScale = ( pState->duckAmount * 0.34f + 1.0f ) - pState->duckAmount;
			const float flWishX = pMd->wish.x;
			const float flWishY = pMd->wish.y;
			pMd->wish.x = flWishX * flScale;
			pMd->wish.y = flWishY * flScale;
			pMd->wish.z = pMd->wish.z * flScale;
			pMd->duckSlowed = 1;
			pMd->maxspeed = flScale * pMd->maxspeed;
		}

		return pCtx->abort == 0;
	}

	// The landing penalty: 1 + landing vz / 2000 within 0.2 .. 1 ( 1 when it is not a number )
	static auto LandingScale( float flLandedVz ) -> float
	{
		const float flScale = flLandedVz * 0.00050000002f + 1.0f;
		float flResult = 1.0f;
		if ( flScale <= 1.0f )
			flResult = flScale >= 0.2f ? flScale : 0.2f;

		return flResult;
	}

	// 0xb03e00: the jump ( CS2 modern jump: the usable press , the bunny hop window , the landing penalty )
	auto Jump( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool
	{
		const float flBlock = pMv->jumpBlockUntil;
		const int32_t nTick = pStep->tick;
		const float flTime = ( static_cast<float>( nTick ) * 0.015625f + pStep->end * 0.015625f ) - static_cast<float>( nTick - pState->tick ) * 0.015625f;
		if ( flBlock != 0.0f && flBlock - flTime > 1.0f )
		{
			pState->lastUsableJumpPress.tick = -1024;
			return false;
		}

		if ( !pState->ground )
			return false;

		const Tick_t HalfWindow0 = TimeToTick( pMv->bhopwindow * 0.5f );
		const Tick_t HalfWindow = SnapTick( HalfWindow0.tick , HalfWindow0.frac );
		const Tick_t Usable = TickNorm( pState->lastUsableJumpPress.tick , pState->lastUsableJumpPress.frac );
		Tick_t Now = TickNorm( pState->tick , pStep->start );
		const Tick_t Landed = TickNorm( pState->lastLanded.tick , pState->lastLanded.frac );

		// The usable press in [ landed - half window , landed + half window )
		const Tick_t WindowStart = TickSub( Landed , HalfWindow );
		bool bInWindow = false;
		if ( TickCmp( Usable , WindowStart ) >= 0 )
		{
			const Tick_t WindowEnd = TickNorm( Landed.tick + HalfWindow.tick , HalfWindow.frac + Landed.frac );
			bInWindow = TickCmp( Usable , WindowEnd ) < 0;
		}

		bool bJump = false;
		if ( !bInWindow )
		{
			if ( !pMv->autobhop || TickCmp( Now , TickNorm( Landed.tick + 1 , Landed.frac + 0.0f ) ) > 0 )
			{
				bJump = TickCmp( Now , TickNorm( Landed.tick + 1 , Landed.frac + 0.0f ) ) >= 0;
				if ( !bJump )
					return false;
			}
		}

		if ( !bJump )
		{
			// A press in the window ( or auto hop right after landing ): the speed of the landing , when it was over the max
			// speed , and the moment of the landing
			if ( pMv->autobhop || pState->landedVelX * pState->landedVelX + pState->landedVelY * pState->landedVelY > pMd->maxspeed * pMd->maxspeed )
			{
				Now = Landed;
				pState->velocity.x = pState->landedVelX;
				pState->velocity.y = pState->landedVelY;
			}
			else if ( TickCmp( Now , TickNorm( Landed.tick + 1 , Landed.frac + 0.0f ) ) < 0 )
			{
				return false;
			}
		}

		pState->lastUsableJumpPress.tick = -1024;
		if ( !pMv->enablebhop )
		{
			const float flCap = pState->maxspeed * 1.1f;
			const float flSpeed = Length( pState->velocity );
			if ( flCap > 0.0f && flSpeed > flCap )
			{
				const float flScale = flCap / flSpeed;
				const float flX = pState->velocity.x , flY = pState->velocity.y;
				pState->velocity.x = flX * flScale;
				pState->velocity.y = flY * flScale;
				pState->velocity.z = pState->velocity.z * flScale;
			}
		}

		const float flZ = pState->origin.z;
		const uint32_t nFlags = pState->flags & ~1u;
		pState->ground = 0;
		pState->flags = nFlags;
		pState->jumpError = flZ - ( ( flZ + SNAP_POS ) - SNAP_POS );

		float flImpulse;
		if ( pState->duckUntilGround || pState->ducking || ( nFlags & 2 ) != 0 )
			flImpulse = pMv->jumpimpulse;
		else
			flImpulse = pMv->jumpimpulse - ( ( pState->gravityScale * pMv->gravity ) * 0.5f ) * 0.0078125f;

		pState->velocity.z = flImpulse;
		pMd->accel2.z = 0.0f;
		pMd->accel.z = 0.0f;

		// The landing penalty: it wears off 0.6 a second since the landing
		const float flLanding = LandingScale( pState->landedVelZ );
		const Tick_t Since = TickSub( Now , Landed );
		const Tick_t SinceNext = TickNorm( Since.tick + 1 , 0.0f + Since.frac );
		float flScale = FMin( 1.0f , TickSeconds( SinceNext ) * 0.60000002f + flLanding );
		const float flStamina = pState->stamina;
		if ( flStamina > 0.0f )
		{
			const float flLeft = 1.0f - flStamina / 100.0f;
			float flClamped = 0.0f;
			if ( flLeft >= 0.0f )
				flClamped = flLeft;
			if ( !( flLeft <= 1.0f ) )
				flClamped = 1.0f;

			flScale = flScale * flClamped;
		}

		pState->velocity.z = flScale * pState->velocity.z;
		pState->lastJump = SnapTick( pState->tick , pStep->start );
		pState->lastJumpVelZ = pState->velocity.z;
		pState->jumpApex = 1;
		if ( pInfo )
		{
			pInfo->jumped = 1;
			pInfo->jumpTime = ( flTime - pStep->dt ) + 0.1f;
		}

		return true;
	}

	// 0xb04430: the jump press ( spam penalty , usable press in the bunny hop window ) , then the jump
	auto CheckJump( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool
	{
		const Tick_t HalfWindow0 = TimeToTick( pMv->bhopwindow * 0.5f );
		const Tick_t HalfWindow = SnapTick( HalfWindow0.tick , HalfWindow0.frac );
		const Tick_t Landed = TickNorm( pState->lastLanded.tick , pState->lastLanded.frac );
		const Tick_t Now = SnapTick( pState->tick , pStep->start );

		// The press of this step: pressed , or released and held again
		const uint32_t nPress = static_cast<uint32_t>( pStep->pressed & 2 ) | ( ( 2u * static_cast<uint8_t>( pStep->released ) ) & 4u ) |
		                        ( static_cast<uint32_t>( pStep->held ) >> 1 & 1u );
		const bool bPress = nPress >= 3;

		bool bNewPress = false;
		if ( bPress )
		{
			const Tick_t LastPress = TickNorm( pState->lastActualJumpPress.tick , pState->lastActualJumpPress.frac );
			pState->lastActualJumpPress = Now;
			const Tick_t SincePress = TickSub( Now , LastPress );
			if ( pMv->jumpspam >= TickSeconds( SincePress ) )
				goto Spam;

			{
				const Tick_t Usable = TickNorm( pState->lastUsableJumpPress.tick , pState->lastUsableJumpPress.frac );
				const Tick_t WindowStart = TickSub( Landed , HalfWindow );
				bool bKeep = false;
				if ( TickCmp( Usable , WindowStart ) >= 0 )
				{
					const Tick_t WindowEnd = TickNorm( HalfWindow.tick + Landed.tick , HalfWindow.frac + Landed.frac );
					bKeep = TickCmp( Usable , WindowEnd ) < 0;
				}

				if ( !bKeep )
					pState->lastUsableJumpPress = Now;
			}
		}

		bNewPress = bPress;
	Spam:
		bool bInWindow = false;
		{
			const Tick_t Usable = TickNorm( pState->lastUsableJumpPress.tick , pState->lastUsableJumpPress.frac );
			const Tick_t WindowStart = TickSub( Landed , HalfWindow );
			if ( TickCmp( Usable , WindowStart ) >= 0 )
			{
				const Tick_t WindowEnd = TickNorm( Landed.tick + HalfWindow.tick , HalfWindow.frac + Landed.frac );
				if ( TickCmp( Usable , WindowEnd ) < 0 )
					bInWindow = true;
				else
					bInWindow = TickCmp( Usable , TickNorm( Landed.tick + 1 , Landed.frac + 0.0f ) ) < 0;
			}
		}

		if ( ( pMv->autobhop && ( pStep->held & 2 ) != 0 ) || bNewPress || bInWindow )
			return Jump( pMv , pState , pMd , pStep , pInfo );

		pState->lastUsableJumpPress.tick = -1024;
		return bInWindow;
	}

	// 0xb02950: ground acceleration ( the walk / duck speed scale , the weapon speed )
	auto Accelerate( MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , const Vec_t* pWishDir , float flWishSpeed ) -> void
	{
		const float flCurrent = ( pState->velocity.z * pWishDir->z + pState->velocity.y * pWishDir->y ) + pState->velocity.x * pWishDir->x;
		float flAdd = 0.0f;
		const float flLeft = flWishSpeed - flCurrent;
		if ( flLeft <= 0.0f )
			return;

		const uint64_t nHeld = pStep->held;
		const bool bDuck = ( nHeld & 4 ) != 0 || pState->ducking || ( pState->flags & 2 ) != 0;
		const bool bWalk = ( nHeld & 0x10000 ) != 0 && !bDuck;
		const float flBase = FMax( flWishSpeed , 250.0f );
		float flScale = 1.0f;
		float flSpeed = flBase;
		float flAccelerate;
		float flStop;

		float flWeapon = 0.0f;
		const bool bWeapon = pMv->accelweaponspeed && ( flWeapon = pMv->weaponMaxspeed , flWeapon > 0.0f );
		if ( bWeapon )
		{
			const float flRatio = FMin( flWeapon / 250.0f , 1.0f );
			flSpeed = flRatio * flBase;
			if ( !bDuck && !bWalk )
			{
				flAccelerate = pMv->accelerate;
				flStop = flBase * flRatio;
				goto Apply;
			}
		}

		if ( bDuck )
		{
			flScale = 0.34f;
			flSpeed = flSpeed * 0.34f;
		}

		flAccelerate = pMv->accelerate;
		flStop = flScale * flBase;
		if ( bWalk )
		{
			const float flWalk = flSpeed * 0.51999998f;
			const float flAlong = FMax( flCurrent , 0.0f );
			flStop = flStop * 0.51999998f;
			if ( flAlong > flWalk - 5.0f )
			{
				const float flFade = 1.0f - FMax( flAlong - ( flWalk - 5.0f ) , 0.0f ) / FMax( flWalk - ( flWalk - 5.0f ) , 0.0f );
				float flClamped = 0.0f;
				if ( flFade >= 0.0f )
					flClamped = flFade;
				if ( !( flFade <= 1.0f ) )
					flClamped = 1.0f;

				flAccelerate = flAccelerate * flClamped;
			}
		}

	Apply:
		const float flDt = pMd->dt;
		if ( flDt > 0.0f )
		{
			float flRate = ( ( flStop * flAccelerate ) * pState->surfaceFriction ) - pMd->drop / flDt;
			if ( flRate > 0.0f )
			{
				flAdd = flDt * flRate;
				if ( flAdd > flLeft )
				{
					flAdd = flLeft;
					flRate = flLeft / flDt;
				}

				const Vec_t Accel = pMd->accel;
				pMd->accel.x = pWishDir->x * flRate + Accel.x;
				pMd->accel.y = pWishDir->y * flRate + Accel.y;
				pMd->accel.z = pWishDir->z * flRate + pMd->accel.z;
			}
		}

		const Vec_t Velocity = pState->velocity;
		pState->velocity.x = pWishDir->x * flAdd + Velocity.x;
		pState->velocity.y = pWishDir->y * flAdd + Velocity.y;
		pState->velocity.z = pWishDir->z * flAdd + pState->velocity.z;
	}

	// The second half of the move acceleration and the base velocity , before a move ( their order )
	static auto HalfAccel( State_t* pState , MoveData_t* pMd ) -> void
	{
		const float flDt = pMd->dt;
		const float flAx = ( pMd->accel.x * flDt ) * 0.5f;
		const float flAy = ( pMd->accel.y * flDt ) * 0.5f;
		const float flAz = ( pMd->accel.z * flDt ) * 0.5f;
		const Vec_t Velocity = pState->velocity;
		pState->velocity.x = Velocity.x - flAx;
		pState->velocity.y = Velocity.y - flAy;
		pState->velocity.z = pState->velocity.z - flAz;
		const Vec_t Accel2 = pMd->accel2;
		pMd->accel2.x = flAx + Accel2.x;
		pMd->accel2.y = flAy + Accel2.y;
		pMd->accel2.z = flAz + pMd->accel2.z;
		const Vec_t After = pState->velocity;
		pState->velocity.x = pState->basevel.x + After.x;
		pState->velocity.y = pState->basevel.y + After.y;
		pState->velocity.z = pState->basevel.z + pState->velocity.z;
	}

	// After a move: the base velocity out , the half acceleration in
	static auto EndAccel( State_t* pState , MoveData_t* pMd ) -> void
	{
		const Vec_t Velocity = pState->velocity;
		const Vec_t Accel2 = pMd->accel2;
		pState->velocity.x = ( Velocity.x - pState->basevel.x ) + Accel2.x;
		pState->velocity.y = ( Velocity.y - pState->basevel.y ) + Accel2.y;
		pState->velocity.z = ( pState->velocity.z - pState->basevel.z ) + Accel2.z;
	}

	// 0xb02be0: a step up onto standable ground
	static auto StepCheck( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , const Vec_t* pVelocity , Trace_t* pTrace , const Vec_t* pPos , StepInfo_t* pInfo ) -> bool
	{
		if ( pTrace->fraction >= 1.0f && !pTrace->startsolid )
			return false;

		if ( pTrace->normal.z >= pMv->walkable )
			return true;

		if ( Length( *pVelocity ) >= 64.0f )
			return false;

		const Hull_t* pHull = HullOf( pMv , pState );
		Hull_t Narrow = *pHull;
		Narrow.mins.x = pHull->mins.x + 2.0f;
		Narrow.maxs.x = pHull->maxs.x + -2.0f;
		Narrow.mins.y = pHull->mins.y + 2.0f;
		Narrow.maxs.y = pHull->maxs.y + -2.0f;

		const Vec_t vecStart = pState->origin;
		const Vec_t vecDown = { pPos->x , pPos->y , pPos->z - pMv->stepsize * 0.5f };
		Trace_t Down{} , Ahead{} , Floor{};
		if ( !TraceHull( pCtx , &vecStart , &vecDown , &Narrow , &Floor , pInfo ) || ( Floor.fraction >= 1.0f && !Floor.startsolid ) )
			return false;

		if ( pMv->walkable > Floor.normal.z )
			return false;

		Vec_t Direction{};
		Normalize( &Direction , &pState->velocity );
		const Vec_t vecFrom = pState->origin;
		const Vec_t vecTo = { Direction.x + vecFrom.x , Direction.y + vecFrom.y , Direction.z + pState->origin.z };
		if ( !TraceHull( pCtx , &vecFrom , &vecTo , HullOf( pMv , pState ) , &Ahead , pInfo ) || Ahead.fraction <= 0.0f )
			return false;

		const float flDrop = pMv->stepsize + 0.0625f;
		const Vec_t vecAhead = Ahead.end;
		const Vec_t vecBelow = { Ahead.end.x , Ahead.end.y , Ahead.end.z - flDrop };
		return TraceHull( pCtx , &vecAhead , &vecBelow , HullOf( pMv , pState ) , &Down , pInfo ) && ( Down.fraction < 1.0f || Down.startsolid ) &&
		       Down.normal.z >= pMv->walkable;
	}

	// 0xb02f80: the move stepped up ( up the step size , the move , down again onto ground )
	static auto StepMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , const Vec_t* pOrigin , const Vec_t* pVelocity , StepInfo_t* pInfo ) -> bool
	{
		const Vec_t vecOldOrigin = pState->origin;
		const Vec_t vecOldVelocity = pState->velocity;
		pState->origin = *pOrigin;
		pState->velocity = *pVelocity;

		Trace_t Trace{};
		const Vec_t vecStart = *pOrigin;
		const Vec_t vecUp = { pOrigin->x , pOrigin->y , pOrigin->z + ( pMv->stepsize + 0.03125f ) };
		if ( !TraceHull( pCtx , &vecStart , &vecUp , HullOf( pMv , pState ) , &Trace , pInfo ) )
		{
			pState->origin = vecOldOrigin;
			pState->velocity = vecOldVelocity;
			return false;
		}

		if ( Trace.fraction > 0.0f )
			pState->origin = Trace.end;

		TryMove( pCtx , pMv , pState , pMd , pInfo );

		const Vec_t vecMoved = pState->origin;
		const float flDrop = pMv->stepsize + 0.0625f;
		const Vec_t vecDown = { vecMoved.x , vecMoved.y , vecMoved.z - flDrop };
		bool bResult;
		if ( TraceHull( pCtx , &vecMoved , &vecDown , HullOf( pMv , pState ) , &Trace , pInfo ) && StepCheck( pCtx , pMv , pState , pVelocity , &Trace , &vecDown , pInfo ) &&
		     Trace.fraction > 0.0f )
		{
			bResult = true;
			pState->origin = Trace.end;
			const float flOldY = vecOldOrigin.y - pOrigin->y;
			const float flOldX = vecOldOrigin.x - pOrigin->x;
			// Farther than the plain move went: keep the step
			if ( flOldX * pVelocity->x + flOldY * pVelocity->y <= ( pState->origin.y - pOrigin->y ) * pVelocity->y + ( pState->origin.x - pOrigin->x ) * pVelocity->x )
			{
				pState->velocity.z = vecOldVelocity.z;
				return true;
			}

			pState->velocity.x = vecOldVelocity.x;
			pState->velocity.y = vecOldVelocity.y;
		}
		else
		{
			pState->velocity.x = vecOldVelocity.x;
			pState->velocity.y = vecOldVelocity.y;
			bResult = false;
			pState->velocity.z = vecOldVelocity.z;
		}

		pState->origin = vecOldOrigin;
		pState->velocity.z = vecOldVelocity.z;
		return bResult;
	}

	// The record of the first hit ( contact point , the move , the hull half size )
	static auto RecordContact( MoveVars_t* pMv , bool bDucked , const Vec_t& vecOrigin , const Vec_t& vecTo , Vec_t* pContact , Vec_t* pDelta , Vec_t* pOffset ) -> void
	{
		const Hull_t& Hull = bDucked ? pMv->hullDuck : pMv->hullStand;
		const float flCx = ( Hull.maxs.x + Hull.mins.x ) * 0.5f;
		const float flCz = ( Hull.maxs.z + Hull.mins.z ) * 0.5f;
		const float flCy = ( Hull.maxs.y + Hull.mins.y ) * 0.5f;
		pContact->x = vecOrigin.x + flCx;
		pContact->y = vecOrigin.y + flCy;
		pContact->z = vecOrigin.z + flCz;
		pDelta->x = vecTo.x - vecOrigin.x;
		pDelta->y = vecTo.y - vecOrigin.y;
		pDelta->z = vecTo.z - vecOrigin.z;
		pOffset->x = Hull.maxs.x - flCx;
		pOffset->y = Hull.maxs.y - flCy;
		pOffset->z = Hull.maxs.z - flCz;
	}

	// 0xb010d0: TryPlayerMove ( 4 bumps , 5 planes , the velocity clipped off every plane with 1/32 more , the crease of two )
	auto TryMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , StepInfo_t* pInfo ) -> void
	{
		float flTime = pMd->dt;
		const Vec_t Primal = pState->velocity;
		const bool bGround = ( pState->flags & 1 ) != 0;
		float flAllFraction = 0.0f;
		float flSpeed = Length( Primal );

		Vec_t Planes[5]{};
		int nPlanes = 0;
		int nAdded = 0;
		const float flMinSpeed = FMax( flSpeed , 1.0f );
		if ( flSpeed == 0.0f )
			return;

		Vec_t Original = Primal;
		int nBumps = 0;
		for ( ;; )
		{
			Vec_t vecEnd = { pState->velocity.x * flTime + pState->origin.x , pState->velocity.y * flTime + pState->origin.y ,
			                 pState->velocity.z * flTime + pState->origin.z };
			if ( pMv->jumpprecision && !bGround && flTime != 0.0f )
			{
				const float flMove = flTime * pState->velocity.z;
				const float flError = flMove + pState->jumpError;
				const float flSnapped = ( flMove + SNAP_POS ) - SNAP_POS;
				vecEnd.z = ( ( ( flError - flSnapped ) + ( flSnapped + SNAP_POS ) ) + pState->origin.z ) - SNAP_POS;
				pState->jumpError = flError - ( vecEnd.z - pState->origin.z );
			}

			if ( nPlanes == 1 )
			{
				vecEnd.x = Planes[0].x * 0.03125f + vecEnd.x;
				vecEnd.y = Planes[0].y * 0.03125f + vecEnd.y;
				vecEnd.z = Planes[0].z * 0.03125f + vecEnd.z;
			}

			const bool bDucked = pState->ducked != 0;
			const Hull_t* pHull = HullOf( pMv , pState );
			if ( pInfo && pInfo->stopOnHit )
			{
				if ( !pInfo->stuck )
				{
					RecordContact( pMv , bDucked , pState->origin , vecEnd , &pInfo->stuckContact , &pInfo->stuckDelta , &pInfo->stuckOffset );
					pInfo->stuck = 1;
				}

				return;
			}

			const Vec_t vecOrigin = pState->origin;
			if ( pCtx->abort || !pCtx->trace )
				return;

			++pCtx->traces;
			if ( pInfo )
				++pInfo->traces;

			Trace_t Trace;
			ClearTrace( &Trace );
			const Vec_t vecStart = vecOrigin;
			if ( !pCtx->trace( pCtx->user , &vecStart , &vecEnd , pHull , &Trace , &pCtx->friction ) || !ValidTrace( Trace ) )
			{
				pCtx->abort = 1;
				return;
			}

			float flFraction = Trace.fraction;
			const float flDistance = flSpeed * flTime;
			if ( flAllFraction == 0.0f && flFraction < 1.0f && flDistance >= 0.03125f && flFraction * flDistance < 0.03125f )
			{
				Trace.fraction = 0.0f;
				flFraction = 0.0f;
			}

			if ( flFraction * flMinSpeed > 0.03125f )
			{
				Original = pState->velocity;
				nPlanes = 0;
				pState->origin.x = Trace.end.x;
				pState->origin.y = Trace.end.y;
				pState->origin.z = Trace.end.z;
				nAdded = 0;
			}

			flAllFraction = flAllFraction + flFraction;
			if ( flFraction == 1.0f )
			{
				if ( flAllFraction == 0.0f && nAdded > 0 )
					goto Stop;

				return;
			}

			const Vec_t Normal = Trace.normal;
			if ( pInfo )
			{
				if ( !pInfo->touched )
				{
					pInfo->hitF64 = Trace.f64;
					pInfo->hitF56 = Trace.f56;
					pInfo->hitNormal = Normal;
					pInfo->hitFraction = flFraction;
					pInfo->entity = Trace.entity;
					pInfo->hitStartsolid = Trace.startsolid;
					RecordContact( pMv , bDucked , vecOrigin , vecEnd , &pInfo->contact , &pInfo->delta , &pInfo->hullOffset );
				}

				++pInfo->planes;
				pInfo->normal = Normal;
				pInfo->touched = 1;
				if ( Normal.z > pMv->walkable )
					pInfo->touchedStand = 1;

				if ( std::fabs( Normal.z ) < 0.69999999f )
				{
					pInfo->wallNormal = Normal;
					pInfo->wall = 1;
				}
			}

			flTime = flTime - flFraction * flTime;
			if ( nPlanes >= 5 )
				goto Stop;

			// Falling onto standable ground with no speed across: done
			if ( !bGround && pState->velocity.z < 0.0f && Trace.entity && !Trace.startsolid && Normal.z >= pMv->standable )
			{
				if ( Length2D( pState->velocity.x , pState->velocity.y ) < 1.0f )
					goto Stop;
			}

			Planes[nPlanes] = Normal;
			++nPlanes;
			++nAdded;

			if ( nPlanes == 1 && !pState->ground )
			{
				// One plane in the air: clip off it ( with the bounce of a wall )
				float flBack = Neg( ( Planes[0].y * Original.y + Planes[0].z * Original.z ) + Planes[0].x * Original.x );
				if ( pMv->walkable >= Planes[0].z )
					flBack = flBack * ( ( 1.0f - pState->surfaceFriction ) * pMv->bounce + 1.0f );

				const float flPush = FMax( 0.0f , flBack ) + 0.03125f;
				Original.x = Planes[0].x * flPush + Original.x;
				Original.y = Planes[0].y * flPush + Original.y;
				Original.z = Planes[0].z * flPush + Original.z;
				pState->velocity = Original;
			}
			else
			{
				int i = 0;
				for ( ; i < nPlanes; ++i )
				{
					const Vec_t& Plane = Planes[i];
					const float flPush = FMax( 0.0f , Neg( ( Original.z * Plane.z + Original.y * Plane.y ) + Original.x * Plane.x ) ) + 0.03125f;
					pState->velocity.x = Plane.x * flPush + Original.x;
					pState->velocity.y = Plane.y * flPush + Original.y;
					pState->velocity.z = Plane.z * flPush + Original.z;

					bool bOk = true;
					for ( int j = 0; j < nPlanes; ++j )
					{
						if ( j == i )
							continue;

						const Vec_t& Other = Planes[j];
						if ( ( pState->velocity.z * Other.z + pState->velocity.y * Other.y ) + pState->velocity.x * Other.x < 0.0f )
						{
							bOk = false;
							break;
						}
					}

					if ( bOk )
						break;
				}

				if ( i == nAdded )
				{
					if ( nPlanes != 2 )
						goto Stop;

					// Along the crease of the two planes
					const Vec_t& A = Planes[0];
					const Vec_t& B = Planes[1];
					Vec_t Cross{};
					Cross.x = B.z * A.y - B.y * A.z;
					Cross.z = B.y * A.x - B.x * A.y;
					Cross.y = B.x * A.z - B.z * A.x;
					Vec_t Dir{};
					Normalize( &Dir , &Cross );
					const float flAlong = ( Dir.z * pState->velocity.z + Dir.y * pState->velocity.y ) + Dir.x * pState->velocity.x;
					pState->velocity.x = Dir.x * flAlong;
					pState->velocity.y = Dir.y * flAlong;
					pState->velocity.z = Dir.z * flAlong;
					if ( pInfo )
					{
						pInfo->plane1 = A;
						pInfo->plane2 = B;
						pInfo->creaseDir = Dir;
						pInfo->crease = 1;
					}
				}

				if ( ( Primal.z * pState->velocity.z + Primal.y * pState->velocity.y ) + Primal.x * pState->velocity.x <= 0.0f )
					goto Stop;
			}

			flSpeed = Length( pState->velocity );
			if ( flSpeed == 0.0f || ++nBumps >= 4 )
			{
				if ( flAllFraction == 0.0f && nAdded > 0 )
					goto Stop;

				return;
			}
		}

	Stop:
		pState->velocity = {};
		pMd->accel.x = 0.0f;
		pMd->accel.y = 0.0f;
		pMd->accel2.x = 0.0f;
		pMd->accel2.y = 0.0f;
		pMd->accel2.z = 0.0f;
		pMd->accel.z = 0.0f;
		if ( pInfo )
			pInfo->stopped = 1;
	}

	// The wish direction of the step on the plane ( forward / right flattened )
	static auto WishDirection( TraceCtx_t* pCtx , MoveData_t* pMd , bool bFlattenAlways , Vec_t* pForward , Vec_t* pRight ) -> void
	{
		*pForward = {};
		*pRight = {};
		AngleVectors( pCtx , pMd->pitch , pMd->yaw , pMd->roll , pForward , pRight );
		if ( bFlattenAlways || pForward->z != 0.0f )
			Normalize2D( pForward );
		if ( bFlattenAlways || pRight->z != 0.0f )
			Normalize2D( pRight );
	}

	// 0xb032b0: the ground move ( friction , acceleration , the move or the step up , stay on the ground )
	auto WalkMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , Step_t* pStep , StepInfo_t* pInfo ) -> bool
	{
		Vec_t Forward{} , Right{};
		WishDirection( pCtx , pMd , false , &Forward , &Right );

		const float flFwd = pMd->wish.x;
		const float flSide = pMd->wish.y;
		Vec_t WishDir{};
		WishDir.z = 0.0f;
		const float flWishY = flSide * Right.y + flFwd * Forward.y;
		WishDir.x = flSide * Right.x + flFwd * Forward.x;
		pMd->wishdir[0] = WishDir.x;
		WishDir.y = flWishY;
		pMd->wishdir[1] = flWishY;
		float flWishSpeed = Normalize2D( &WishDir );

		// The friction speed stashed for the subtick moves of the tick
		bool bStashCheck = false;
		bool bSkip = false;
		if ( pState->useStashed )
		{
			if ( pState->stashedUntilFrac != pMd->start )
				bSkip = true;
			else
			{
				bStashCheck = true;
				pState->useStashed = 0;
			}
		}

		if ( !bSkip )
		{
			const float flSpeed = Quantize( &pMv->speedCoder , Length2D( pState->velocity.x , pState->velocity.y ) );
			if ( ( bStashCheck && pState->stashedSpeed != flSpeed ) || pState->walkWishVel[0] != pMd->wishdir[0] || pState->walkWishVel[1] != pMd->wishdir[1] )
			{
				pState->stashedSpeed = flSpeed;
				pState->useStashed = 1;
				pState->stashedUntilFrac = pMd->start;
				pState->stashChanged = 1;
			}
		}

		pMd->accel2.z = 0.0f;
		pMd->accel.z = 0.0f;
		pState->velocity.z = 0.0f;
		pState->fallVelocity = 0.0f;
		const float flSpeed = Length2D( pState->velocity.x , pState->velocity.y );
		const float flFrictionSpeed = pState->useStashed ? pState->stashedSpeed : Quantize( &pMv->speedCoder , flSpeed );

		// Friction
		if ( flFrictionSpeed >= 0.1f )
		{
			float flDrop = 0.0f;
			if ( pState->ground )
			{
				const float flDt = pMd->dt;
				float flRate = ( ( pState->surfaceFriction * pMv->friction ) * pMv->entFriction ) * FMax( pMv->stopspeed , flFrictionSpeed );
				flDrop = pMd->dt * flRate;
				if ( flSpeed > 0.0f && flDt > 0.0f )
				{
					if ( flDrop > flSpeed )
						flRate = flSpeed / flDt;

					Vec_t Flat = { pState->velocity.x , pState->velocity.y , 0.0f };
					Vec_t Dir{};
					Normalize( &Dir , &Flat );
					const Vec_t Accel = pMd->accel;
					pMd->accel.x = Accel.x - Dir.x * flRate;
					pMd->accel.y = Accel.y - Dir.y * flRate;
					pMd->accel.z = pMd->accel.z - Dir.z * flRate;
				}
			}

			pMd->drop = FMax( 0.0f , Neg( flSpeed - flDrop ) );
			if ( flSpeed > 0.0f )
			{
				const float flScale = FMax( 0.0f , flSpeed - flDrop ) / flSpeed;
				const Vec_t Velocity = pState->velocity;
				pState->velocity.x = flScale * Velocity.x;
				pState->velocity.y = flScale * Velocity.y;
				pState->velocity.z = flScale * pState->velocity.z;
			}
		}

		CheckVelocity( pState , pMv->maxvelocity );
		if ( flWishSpeed != 0.0f )
			flWishSpeed = FMin( flWishSpeed , pMd->maxspeed );

		Vec_t Dir = WishDir;
		Accelerate( pMv , pState , pMd , pStep , &Dir , flWishSpeed );
		pMd->accel2.z = 0.0f;
		pMd->accel.z = 0.0f;
		pState->velocity.z = 0.0f;

		const float flAfter = Length( pState->velocity );
		const float flMax = pMd->maxspeed;
		if ( flAfter > flMax )
		{
			const Vec_t Before = pState->velocity;
			const float flScale = flMax / flAfter;
			pState->velocity.x = Before.x * flScale;
			pState->velocity.y = Before.y * flScale;
			pState->velocity.z = pState->velocity.z * flScale;
			const float flDt = pMd->dt;
			if ( pMd->dt > 0.0f )
			{
				const float flInv = 1.0f / flDt;
				const Vec_t Accel = pMd->accel;
				pMd->accel.x = ( pState->velocity.x - Before.x ) * flInv + Accel.x;
				pMd->accel.y = ( pState->velocity.y - Before.y ) * flInv + Accel.y;
				pMd->accel.z = ( pState->velocity.z - 0.0f ) * flInv + pMd->accel.z;
			}
		}

		HalfAccel( pState , pMd );

		const float flDt = pMd->dt;
		const float flLeft = 0.015625f - pMd->dt * 0.5f;
		const float flVx = pMd->accel.x * flLeft + pState->velocity.x;
		const float flVy = pMd->accel.y * flLeft + pState->velocity.y;
		const float flVz = pMd->accel.z * flLeft + pState->velocity.z;
		if ( Sqrt( ( flVz * flVz + flVy * flVy ) + flVx * flVx ) < 1.0f )
		{
			pState->velocity = {};
			pMd->accel = {};
			pMd->accel2 = {};
			const Vec_t Velocity = pState->velocity;
			pState->velocity.x = ( Velocity.x - pState->basevel.x ) + 0.0f;
			pState->velocity.y = ( Velocity.y - pState->basevel.y ) + 0.0f;
			pState->velocity.z = ( pState->velocity.z - pState->basevel.z ) + 0.0f;
			return pCtx->abort == 0;
		}

		// The move straight to the end , else TryPlayerMove and the step up
		const Vec_t vecOrigin = pState->origin;
		const Vec_t vecEnd = { pState->velocity.x * flDt + vecOrigin.x , pState->velocity.y * flDt + vecOrigin.y , pState->origin.z };
		Trace_t Trace{};
		if ( !TraceHull( pCtx , &vecOrigin , &vecEnd , HullOf( pMv , pState ) , &Trace , pInfo ) )
			return false;

		if ( Trace.fraction == 1.0f )
		{
			pState->origin = Trace.end;
		}
		else
		{
			const Vec_t vecBeforeVelocity = pState->velocity;
			const Vec_t vecBeforeOrigin = pState->origin;
			TryMove( pCtx , pMv , pState , pMd , pInfo );
			if ( !StepMove( pCtx , pMv , pState , pMd , &vecBeforeOrigin , &vecBeforeVelocity , pInfo ) )
			{
				const float flLength = Length( vecBeforeVelocity );
				if ( flLength > 0.0f )
				{
					const float flMin = pMv->stepmovevelmin;
					if ( flMin > flLength && ( pMd->wish.x != 0.0f || pMd->wish.y != 0.0f ) )
					{
						const float flScale = flMin / flLength;
						const Vec_t vecFaster = { vecBeforeVelocity.x * flScale , vecBeforeVelocity.y * flScale , vecBeforeVelocity.z * flScale };
						StepMove( pCtx , pMv , pState , pMd , &vecBeforeOrigin , &vecFaster , pInfo );
					}
				}
			}
		}

		EndAccel( pState , pMd );

		// Stay on the ground: up 2 , down the step size
		const Vec_t vecHere = pState->origin;
		const Vec_t vecUp = { vecHere.x , vecHere.y , pState->origin.z + 2.0f };
		const float flDown = pState->origin.z - pMv->stepsize;
		Trace_t Ground{};
		const Vec_t vecFrom = pState->origin;
		if ( TraceHull( pCtx , &vecFrom , &vecUp , HullOf( pMv , pState ) , &Ground , pInfo ) )
		{
			const Vec_t vecTop = Ground.end;
			const Vec_t vecDown = { vecHere.x , vecHere.y , flDown };
			if ( TraceHull( pCtx , &vecTop , &vecDown , HullOf( pMv , pState ) , &Ground , pInfo ) && Ground.fraction > 0.0f && Ground.fraction < 1.0f && !Ground.startsolid &&
			     Ground.normal.z >= pMv->walkable )
			{
				if ( std::fabs( pState->origin.z - Ground.end.z ) > 0.015625f )
					pState->origin = Ground.end;
			}
		}

		if ( pInfo )
			pInfo->walked = 1;

		return pCtx->abort == 0;
	}

	struct AirCbArgs_t
	{
		Vec_t velocity;
		Vec_t origin;
		float fwd;
		float side;
		float maxspeed;
		float dt;
		float start;
		float end;
		float pitch;
		float yaw;
		float friction;
		float airaccelerate;
		float airmaxwish;
	};

	using AirCb_t = float( __fastcall* )( void* pUser , AirCbArgs_t* pArgs );

	// 0xb02230: the air move ( air acceleration capped at sv_air_max_wishspeed , gravity , the apex , TryPlayerMove )
	auto AirMove( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , MoveData_t* pMd , StepInfo_t* pInfo ) -> void
	{
		CheckVelocity( pState , pMv->maxvelocity );
		if ( pMv->airCb )
		{
			AirCbArgs_t Args{};
			Args.velocity = pState->velocity;
			Args.origin = pState->origin;
			Args.fwd = pMd->wish.x;
			Args.side = pMd->wish.y;
			Args.maxspeed = pMd->maxspeed;
			Args.dt = pMd->dt;
			Args.start = pMd->start;
			Args.end = pMd->end;
			Args.pitch = pMd->pitch;
			Args.yaw = pMd->yaw;
			Args.friction = pState->surfaceFriction;
			Args.airaccelerate = pMv->airaccelerate;
			Args.airmaxwish = pMv->airmaxwish;
			const float flYaw = reinterpret_cast<AirCb_t>( pMv->airCb )( pMv->airCbUser , &Args );
			pMd->yaw = flYaw;
			if ( !Finite( flYaw ) )
			{
				pCtx->abort = 1;
				return;
			}
		}

		Vec_t Forward{} , Right{};
		WishDirection( pCtx , pMd , true , &Forward , &Right );
		Vec_t WishDir{};
		WishDir.z = 0.0f;
		const float flWishY = Forward.y * pMd->wish.x + Right.y * pMd->wish.y;
		WishDir.x = Forward.x * pMd->wish.x + Right.x * pMd->wish.y;
		WishDir.y = flWishY;
		float flWishSpeed = Normalize2D( &WishDir );
		if ( flWishSpeed != 0.0f )
			flWishSpeed = FMin( flWishSpeed , pMd->maxspeed );

		// Past the apex of the jump: the first tick down
		bool bApex = false;
		if ( pState->jumpApex && !pState->ground )
		{
			const float flVz = pState->velocity.z;
			if ( flVz <= 0.0f )
			{
				pState->jumpApex = 0;
				bApex = flVz > Neg( pMv->gravity * 0.5f ) * 0.015625f;
			}
		}

		const float flCurrent = ( WishDir.y * pState->velocity.y + pState->velocity.z * WishDir.z ) + WishDir.x * pState->velocity.x;
		const float flLeft = FMin( pMv->airmaxwish , flWishSpeed ) - flCurrent;
		if ( flLeft > 0.0f && pMd->dt > 0.0f )
		{
			const float flAccel = ( ( flWishSpeed * pMv->airaccelerate ) * pState->surfaceFriction ) * pMd->dt;
			float flHalf = flAccel * 0.5f;
			const float flAdd = FMin( flLeft , flAccel * 0.5f );
			if ( flLeft >= flAccel * 0.5f )
			{
				if ( flLeft < flAccel )
					flHalf = flLeft - flHalf;

				const Vec_t Accel2 = pMd->accel2;
				const float flY = WishDir.y * flHalf + Accel2.y;
				const float flZ = WishDir.z * flHalf + pMd->accel2.z;
				pMd->accel2.x = WishDir.x * flHalf + Accel2.x;
				pMd->accel2.y = flY;
				pMd->accel2.z = flZ;
			}

			const Vec_t Velocity = pState->velocity;
			pState->velocity.x = flAdd * WishDir.x + Velocity.x;
			pState->velocity.y = flAdd * WishDir.y + Velocity.y;
			pState->velocity.z = flAdd * WishDir.z + pState->velocity.z;
		}

		// Gravity , the base velocity up
		const float flGravity = pState->gravityScale * pMv->gravity;
		pState->velocity.z = pState->velocity.z - flGravity * pMd->dt;
		pMd->accel.z = pMd->accel.z - flGravity;
		const float flBaseZ = pState->basevel.z;
		pState->velocity.z = flBaseZ * pMd->dt + pState->velocity.z;
		pMd->accel.z = flBaseZ + pMd->accel.z;
		pState->basevel.z = 0.0f;
		CheckVelocity( pState , pMv->maxvelocity );

		HalfAccel( pState , pMd );

		if ( !pMv->legacyjump )
		{
			const float flAz = pMd->accel.z;
			pMd->az = flAz;
			pMd->z0 = pState->origin.z;
			pMd->vz = pState->velocity.z - ( flAz * pMd->dt ) * 0.5f;
		}

		const Vec_t Velocity = pState->velocity;
		const float flSpeed = Length2D( Velocity.x , Velocity.y );
		if ( bApex && flSpeed > 0.0f )
		{
			// The apex tick: the move across first ( at least 3/32 a step ) , then straight up / down
			const Vec_t Accel = pMd->accel;
			const Vec_t Accel2 = pMd->accel2;
			pState->velocity.z = 0.0f;
			const float flDt = pMd->dt;
			if ( flDt * flSpeed < 0.09375f && flDt > 0.0f )
			{
				const float flScale = ( 1.0f / flDt ) * 0.09375f;
				pState->velocity.x = WishDir.x * flScale;
				pState->velocity.y = WishDir.y * flScale;
				pState->velocity.z = WishDir.z * flScale;
			}

			TryMove( pCtx , pMv , pState , pMd , pInfo );
			pState->velocity.x = 0.0f;
			pState->velocity.y = 0.0f;
			pState->velocity.z = Velocity.z;
			TryMove( pCtx , pMv , pState , pMd , pInfo );
			pState->velocity.x = Velocity.x;
			pState->velocity.y = Velocity.y;
			pState->velocity.z = Velocity.z;
			pMd->accel.x = Accel.x;
			pMd->accel.y = Accel.y;
			pMd->accel2.x = Accel2.x;
			pMd->accel2.y = Accel2.y;
			pMd->accel.z = Accel.z;
			pMd->accel2.z = Accel2.z;
		}
		else
		{
			TryMove( pCtx , pMv , pState , pMd , pInfo );
		}

		EndAccel( pState , pMd );
	}

	// 0xb05450: one step of the movement ( the wish , categorize , duck , jump , the ground or the air move , the landing )
	auto MoveStep( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , Step_t* pStep , StepInfo_t* pInfo ) -> bool
	{
		uint32_t nFlags = pState->flags;
		MoveData_t Md;
		std::memset( &Md , 0 , sizeof( Md ) );
		Md.roll = pStep->roll;
		const bool bGround = ( nFlags & 1 ) != 0;
		Md.inAir = !bGround;
		Md.duckSlowed = 0;
		Md.dt = pStep->dt;
		Md.end = pStep->end;
		Md.yaw = pStep->yaw;
		Md.start = pStep->start;
		Md.pitch = pStep->pitch;

		float flFwd = pStep->fwd;
		float flSide = pStep->side;
		float flUp = pStep->up;
		if ( pMv->quantizeinput )
		{
			flFwd = std::roundf( flFwd );
			flSide = std::roundf( flSide );
			flUp = std::roundf( flUp );
		}

		// The max speed: the player's , the server's , 260 , the weapon's
		float flMax = pMv->maxspeed;
		if ( pState->maxspeed > 0.0f )
			flMax = MinSS( pState->maxspeed , flMax );

		float flSpeed = MinSS( 260.0f , flMax );
		if ( pMv->weaponMaxspeed > 0.0f )
			flSpeed = MinSS( pMv->weaponMaxspeed , flSpeed );

		// Walk ( shift ): 0.52 below 0.52 of it + 25
		if ( ( pStep->held & 0x10004 ) == 0x10000 && !pState->ducking )
		{
			nFlags = pState->flags;
			if ( ( nFlags & 2 ) == 0 )
			{
				const float flCurrent = Sqrt( ( pState->velocity.y * pState->velocity.y + pState->velocity.z * pState->velocity.z ) +
				                              pState->velocity.x * pState->velocity.x );
				if ( flSpeed * 0.51999998f + 25.0f > flCurrent )
					flSpeed = flSpeed * 0.51999998f;
			}
		}

		float flWish = flSpeed * ( bGround ? pState->velocityModifier : 1.0f );
		const float flStamina = pState->stamina;
		if ( flStamina > 0.0f )
		{
			const float flLeft = 1.0f - flStamina / 100.0f;
			const float flScale = 0.0f > flLeft ? 0.0f : MinSS( 1.0f , flLeft );
			flWish = flWish * ( flScale * flScale );
		}

		if ( !pMv->legacyjump && bGround )
		{
			float flLanding = 0.2f;
			const float flScale = pState->landedVelZ * 0.00050000002f + 1.0f;
			if ( flScale >= 0.2f )
				flLanding = MinSS( 1.0f , flScale );

			const Tick_t Now = TickNorm( pState->tick , pStep->start );
			const Tick_t Landed = TickNorm( pState->lastLanded.tick , pState->lastLanded.frac );
			const int32_t nSince = TickSub( Now , Landed ).tick;
			nFlags = pState->flags;
			flWish = flWish * MinSS( ( static_cast<float>( nSince ) * 0.015625f ) * 1.1111894f + flLanding * flLanding , 1.0f );
		}

		Md.wish.x = flWish * flFwd;
		Md.wish.y = flWish * flSide;
		Md.wish.z = flWish * flUp;
		Md.maxspeed = flWish;
		if ( pState->stamina > 0.0f )
			pState->stamina = MaxSS( pState->stamina - pMv->staminarecovery * pStep->dt , 0.0f );

		const uint8_t bWasGround = nFlags & 1;
		uint8_t nKind = 45;
		if ( pMv->optimized )
		{
			if ( pState->velocity.z > 250.0f )
			{
				pState->flags &= ~1u;
				nKind = 117;
				pState->ground = 0;
			}
		}
		else
		{
			Categorize( pCtx , pMv , pState , &Md , false , pInfo );
			nKind = 99;
		}

		if ( pInfo )
		{
			pInfo->kind = nKind;
			pInfo->wasGround = bWasGround;
			pInfo->isGround = pState->flags & 1;
		}

		if ( !pState->ground )
		{
			const float flFall = pState->fallVelocity;
			pState->fallVelocity = flFall <= 0.0f ? Neg( pState->velocity.z ) : MaxSS( flFall , Neg( pState->velocity.z ) );
		}

		if ( !Duck( pCtx , pMv , pState , &Md , pStep , pInfo ) )
			return false;

		if ( pMv->jumpEnabled && !pMv->legacyjump )
			CheckJump( pMv , pState , &Md , pStep , pInfo );

		if ( pState->flags & 1 )
		{
			if ( !WalkMove( pCtx , pMv , pState , &Md , pStep , pInfo ) )
				return false;
		}
		else
		{
			AirMove( pCtx , pMv , pState , &Md , pInfo );
		}

		if ( pCtx->abort || ( pInfo && pInfo->stuck ) )
			return false;

		Categorize( pCtx , pMv , pState , &Md , ( pState->flags & 1 ) != 0 , pInfo );
		CheckVelocity( pState , pMv->maxvelocity );

		nFlags = pState->flags;
		if ( nFlags & 1 )
		{
			const float flFall = pState->fallVelocity;
			pState->velocity.z = 0.0f;
			if ( flFall > 0.0f )
			{
				if ( !pMv->legacyjump )
				{
					// The landing: the moment and the speed of it within the step ( the fall solved to the height it ended at )
					float flEnd = Md.end;
					float flVz;
					const float flDown = pState->origin.z - Md.z0;
					float flDisc = 0.0f;
					if ( flDown >= 0.0f || Md.vz >= 0.0f || Md.az >= 0.0f || ( flDisc = ( Md.az + Md.az ) * flDown + Md.vz * Md.vz , flDisc < 0.0f ) )
					{
						flVz = Neg( flFall );
					}
					else
					{
						const float flRoot = Sqrt( flDisc );
						const float flT = ( Neg( Md.vz ) - flRoot ) / Md.az;
						const float flTime = flT >= 0.0f ? FMin( Md.dt , ( Neg( Md.vz ) - flRoot ) / Md.az ) : 0.0f;
						flEnd = flTime * 64.0f + Md.start;
						flVz = flTime * Md.az + Md.vz;
					}

					pState->lastLanded = SnapTick( pState->tick , flEnd );
					const float flX = pState->velocity.x;
					pState->landedVelX = Quantize( &pMv->speedCoder , flX );
					const float flY = pState->velocity.y;
					pState->landedVelY = Quantize( &pMv->speedCoder , flY );
					pState->landedVelZ = Quantize( &pMv->speedCoder , flVz );
					nFlags = pState->flags;
				}

				pState->jumpApex = 0;
				pState->fallVelocity = 0.0f;
			}

			if ( nFlags & 1 )
			{
				const float flModifier = pState->velocityModifier;
				if ( flModifier < 1.0f )
				{
					const float flNew = Md.dt * 0.40000001f + flModifier;
					pState->velocityModifier = flNew >= 0.0f ? FMin( 1.0f , flNew ) : 0.0f;
				}
			}
		}

		pState->walkWishVel[0] = Md.wishdir[0];
		pState->walkWishVel[1] = Md.wishdir[1];
		if ( pInfo && Md.inAir && ( nFlags & 1 ) != 0 )
			pInfo->landed = 1;

		return true;
	}

	// The list of the subtick moves the tick splits at ( 0xb05300 ): sorted , one per moment
	struct SplitList_t
	{
		Split_t* pList;
		int nCount;
		int nMax;
	};

	static auto InsertSplit( SplitList_t& List , float flWhen ) -> void
	{
		if ( !Finite( flWhen ) || !( flWhen > 0.0f ) || !( flWhen < 1.0f ) || List.nCount >= List.nMax )
			return;

		int i = 0;
		while ( i < List.nCount && flWhen > List.pList[i].when )
			++i;

		if ( i < List.nCount && List.pList[i].when == flWhen )
			return;

		Split_t Split{};
		Split.when = flWhen;
		if ( i < List.nCount )
		{
			Split.pitch = List.pList[i].pitch;
			Split.yaw = List.pList[i].yaw;
		}

		for ( int j = List.nCount; j > i; --j )
			List.pList[j] = List.pList[j - 1];

		List.pList[i] = Split;
		++List.nCount;
	}

	// 0xb04a10: the moments the tick splits at ( the subtick moves of the command , the stashed friction , the landing
	// penalty , the bunny hop window , the grenade stash , the apex , the forced ones )
	auto BuildSplits( const Cmd_t* pCmd , Io_t* pIo , const JumpVars_t* pJv , Split_t* pOut ) -> int
	{
		if ( !CheckCmd( pCmd , pIo ) )
			return -1;

		const int nMax = 72;
		float flPitch = pCmd->pitch;
		float flYaw = pCmd->yaw;
		int nCount = 0;
		for ( int i = 0; i < pCmd->count && nCount < nMax - 1; ++i )
		{
			const CmdEntry_t& Entry = pCmd->e[i];
			Split_t& Split = pOut[nCount++];
			std::memset( &Split , 0 , sizeof( Split ) );
			const float flWhen = ( Entry.flags & 4 ) ? Entry.when : 0.0f;
			Split.when = ( flWhen + SNAP_FRAC ) - SNAP_FRAC;
			if ( ( Entry.flags & 1 ) && Entry.button )
			{
				Split.button = Entry.button;
				Split.pressed = ( Entry.flags & 2 ) ? Entry.pressed : 0;
				if ( Entry.button & 0x801 )
				{
					Split.button = 0;
					Split.pressed = 0;
				}
			}
			else
			{
				Split.fwd = ( Entry.flags & 8 ) ? Entry.fwd : 0.0f;
				Split.side = ( Entry.flags & 0x10 ) ? Entry.side : 0.0f;
			}

			flPitch = flPitch + ( ( Entry.flags & 0x20 ) ? Entry.dpitch : 0.0f );
			Split.pitch = flPitch;
			flYaw = flYaw + ( ( Entry.flags & 0x40 ) ? Entry.dyaw : 0.0f );
			Split.yaw = flYaw;
		}

		{
			Split_t& Last = pOut[nCount];
			std::memset( &Last , 0 , sizeof( Last ) );
			Last.when = 1.0f;
			Last.pitch = pCmd->pitch;
			Last.yaw = pCmd->yaw;
			++nCount;
		}

		// Moves that change nothing go
		for ( int i = nCount - 2; i >= 0; --i )
		{
			const Split_t& Split = pOut[i];
			if ( !Split.button && Split.fwd == 0.0f && Split.side == 0.0f && Split.pitch == pOut[i + 1].pitch && Split.yaw == pOut[i + 1].yaw )
			{
				for ( int j = i; j < nCount - 1; ++j )
					pOut[j] = pOut[j + 1];

				--nCount;
			}
		}

		SplitList_t List{ pOut , nCount , nMax };
		if ( pIo->useStashed )
			InsertSplit( List , pIo->stashedUntilFrac );

		if ( !pJv->legacy )
		{
			const Tick_t Landed = TickNorm( pIo->landed.tick , pIo->landed.frac );
			const float flLanding = LandingScale( pIo->landedVz );
			const Tick_t Since = TickSub( Tick_t{ pIo->tick , 0.0f } , Landed );
			if ( FMin( 1.0f , ( static_cast<float>( TickNorm( Since.tick , Since.frac ).tick ) * 0.015625f ) * 1.1111894f + flLanding * flLanding ) < 1.0f )
				InsertSplit( List , Landed.frac );

			// The ends of the bunny hop window around the landing
			const Tick_t HalfWindow0 = TimeToTick( pJv->bhopwindow * 0.5f );
			const Tick_t Offsets[2] = { SnapTick( HalfWindow0.tick , HalfWindow0.frac ) , Tick_t{ 1 , 0.0f } };
			for ( const Tick_t& Offset : Offsets )
			{
				const Tick_t Edge = TickNorm( Offset.tick + Landed.tick , Offset.frac + Landed.frac );
				if ( Edge.tick == pIo->tick && Finite( Edge.frac ) && Edge.frac > 0.0f && Edge.frac < 1.0f )
					InsertSplit( List , Edge.frac );
			}
		}

		const float flStash = pIo->stashWhen;
		if ( flStash != 0.0f )
		{
			const Tick_t Stash = TimeToTick( flStash );
			if ( Stash.tick == pIo->tick )
				InsertSplit( List , Stash.frac );
		}

		// The apex of the jump within the tick
		if ( pIo->apex && pIo->notGround && pIo->walkType )
		{
			const float flVz = pIo->qvz;
			if ( flVz > 0.0f )
			{
				const float flHalf = ( ( pIo->gravityScale * pJv->gravity ) * 0.015625f ) * 0.5f;
				const float flDv = pIo->basevelZ * 0.015625f - ( flHalf + flHalf );
				if ( flVz + flDv <= 0.0f )
				{
					const Tick_t Apex = TickNorm( pIo->tickbase , Neg( flVz ) / flDv );
					if ( Apex.tick < pIo->tickbase + 1 )
						InsertSplit( List , Apex.frac );
				}
			}
		}

		const float flTickStart = static_cast<float>( pIo->tickbase ) * 0.015625f;
		const float flTickEnd = static_cast<float>( pIo->tickbase + 1 ) * 0.015625f;
		for ( const float flForce : pIo->forceWhen )
		{
			if ( flForce >= flTickStart && flTickEnd >= flForce )
			{
				const float flWhen = ( flForce - flTickStart ) * 64.0f;
				if ( flWhen > 0.001f && flWhen < 0.99900001f )
					InsertSplit( List , flWhen );
			}
		}

		return List.nCount;
	}

	// 0xaff970: the steps between the splits , the keys and analog moves as they change
	auto BuildSteps( const Split_t* pSplits , int nSplits , const float* pAngles , const Io_t* pIo , bool bSubtickAngles , Step_t* pOut ) -> int
	{
		// Button state from ( held , pressed , released ) and the new press: the next state
		static constexpr uint8_t TableHeld[16] = { 0 , 3 , 2 , 1 , 2 , 5 , 4 , 3 , 4 , 7 , 6 , 5 , 6 , 5 , 4 , 7 };
		static constexpr uint8_t TableFree[16] = { 0 , 3 , 2 , 1 , 2 , 1 , 0 , 3 , 0 , 3 , 2 , 1 , 2 , 1 , 0 , 3 };

		float flFwd = 0.0f , flSide = 0.0f , flUp = 0.0f;
		if ( !pIo->f56 )
		{
			const uint64_t nHeld = pIo->buttons[0];
			if ( nHeld & 0x18 )
			{
				flFwd = pIo->cmdMove.x;
				if ( !Finite( flFwd ) || std::fabs( flFwd ) >= 10.0f )
					flFwd = 0.0f;
			}

			if ( nHeld & 0x600 )
			{
				flSide = pIo->cmdMove.y;
				if ( !Finite( flSide ) || std::fabs( flSide ) >= 10.0f )
					flSide = 0.0f;
			}

			flUp = pIo->cmdMove.z;
			if ( !Finite( flUp ) || std::fabs( flUp ) >= 10.0f )
				flUp = 0.0f;
		}

		uint64_t nHeld = pIo->buttons[0];
		uint64_t nPressed = pIo->buttons[1];
		uint64_t nReleased = pIo->buttons[2];
		uint64_t nSeen = 0;
		float flStart = 0.0f;
		int nSteps = 0;
		for ( int i = 0; i < nSplits; ++i )
		{
			const Split_t& Split = pSplits[i];
			if ( flStart != Split.when )
			{
				if ( nSteps >= 72 )
					return -1;

				Step_t& Step = pOut[nSteps++];
				Step.start = flStart;
				Step.end = Split.when;
				Step.dt = ( Split.when - flStart ) * 0.015625f;
				if ( bSubtickAngles )
				{
					Step.pitch = Split.pitch;
					Step.yaw = Split.yaw;
				}
				else
				{
					Step.pitch = pAngles[0];
					Step.yaw = pAngles[1];
				}

				Step.fwd = flFwd;
				Step.side = flSide;
				Step.up = flUp;
				Step.held = nHeld;
				Step.pressed = nPressed;
				Step.released = nReleased;
				Step.roll = 0.0f;
				Step.tick = pIo->tickbase;
				flStart = Split.when;
				nSeen = 0;
			}

			const uint64_t nButton = Split.button;
			if ( nButton )
			{
				const uint8_t* pTable = ( nButton & nSeen ) ? TableHeld : TableFree;
				nSeen |= nButton;
				const uint32_t nIndex = ( ( nButton & nHeld ) ? 1u : 0u ) | ( ( nPressed & nButton ) ? 2u : 0u ) | ( ( nReleased & nButton ) ? 4u : 0u );
				const uint8_t nNext = pTable[2 * nIndex + ( Split.pressed ? 1 : 0 )];
				const uint64_t nClear = nHeld & ~nButton;
				nHeld = ( nNext & 1 ) ? ( nClear | nButton ) : nClear;
				nPressed &= ~nButton;
				if ( nNext & 2 )
					nPressed |= nButton;
				nReleased &= ~nButton;
				if ( nNext & 4 )
					nReleased |= nButton;

				// The movement keys move the analog move by 1
				if ( nButton == 8 || nButton == 16 || nButton == 512 || nButton == 1024 )
				{
					float flDelta = ( nButton == 8 || nButton == 512 ) ? 1.0f : -1.0f;
					if ( !Split.pressed )
						flDelta = Neg( flDelta );

					if ( nButton == 8 || nButton == 16 )
						flFwd = flFwd + flDelta;
					else
						flSide = flSide + flDelta;
				}
			}
			else
			{
				flFwd = flFwd + Split.fwd;
				flSide = flSide + Split.side;
			}
		}

		return nSteps;
	}

	// 0xaff5a0: the vertical speed of the jump at a tick , as the server sends it ( +- 16384 )
	static auto JumpVz( int32_t nTick , Tick_t Jump , float flJumpVz , float flGravity ) -> float
	{
		const Tick_t Since = TickSub( TickNorm( nTick , 0.0f ) , TickNorm( Jump.tick , Jump.frac ) );
		const float flVz = flJumpVz - TickSeconds( Since ) * flGravity;
		if ( !( flVz >= -16384.0f ) )
			return -16384.0f;

		return std::fminf( 16384.0f , flVz );
	}

	// 0xaff7c0: the velocity the tick starts with ( the base velocity in , as the server sends it , the fall from the jump
	// when that is what was sent )
	auto StartVelocity( MoveVars_t* pMv , State_t* pState , int32_t nTick , Vec_t* pOut , Vec_t* pOut2 ) -> void
	{
		Vec_t Velocity = pState->velocity;
		if ( pState->basevel.x != 0.0f || pState->basevel.y != 0.0f || pState->basevel.z != 0.0f )
		{
			Velocity.z = pState->velocity.z + pState->basevel.z * 1.0078125f;
			const float flY = pState->basevel.y * 1.0078125f;
			Velocity.x = pState->velocity.x + pState->basevel.x * 1.0078125f;
			Velocity.y = pState->velocity.y + flY;
		}

		if ( pMv->coderValid )
		{
			Velocity.x = Quantize( &pMv->velCoder[0] , Velocity.x );
			Velocity.y = Quantize( &pMv->velCoder[1] , Velocity.y );
			Velocity.z = Quantize( &pMv->velCoder[2] , Velocity.z );
		}

		if ( pOut2 )
			*pOut2 = Velocity;

		*pOut = Velocity;
		if ( pState->flags & 1 )
			return;

		const float flJump = JumpVz( nTick , pState->lastJump , pState->lastJumpVelZ , pState->gravityScale * pMv->gravity );
		if ( pMv->coderValid && pMv->speedCoder.valid )
		{
			if ( Velocity.z != Quantize( &pMv->speedCoder , flJump ) )
				return;
		}
		else if ( !Finite( flJump ) || !( std::fabs( flJump - Velocity.z ) <= 0.03125f ) )
		{
			return;
		}

		pOut->z = flJump;
	}

	// 0xb5a020: the tick before the steps ( base velocity , the start velocity , the splits and the steps )
	auto PreTick( MoveVars_t* pMv , State_t* pState , const Cmd_t* pCmd , Io_t* pIo , Steps_t* pSteps ) -> bool
	{
		const float flBaseX = pState->basevel.x;
		if ( flBaseX != 0.0f || pState->basevel.y != 0.0f || pState->basevel.z != 0.0f )
		{
			const float flY = pState->basevel.y * 1.0078125f;
			pState->basevel.x = 0.0f;
			pState->basevel.y = 0.0f;
			const float flX = flBaseX * 1.0078125f + pState->velocity.x;
			pState->velocity.y = flY + pState->velocity.y;
			const float flZ = pState->basevel.z;
			pState->basevel.z = 0.0f;
			pState->velocity.x = flX;
			pState->velocity.z = flZ * 1.0078125f + pState->velocity.z;
		}

		if ( ( pState->flags & 1 ) == 0 )
			pState->fallVelocity = Neg( pState->velocity.z );

		pState->tick = pIo->tick;
		pState->stashChanged = 0;

		Vec_t Start{} , Start2{};
		StartVelocity( pMv , pState , pIo->tick , &Start , &Start2 );
		pIo->notGround = ( pState->flags & 1 ) == 0;
		pIo->apex = pState->jumpApex;
		pIo->qvz = Start2.z;
		pIo->basevelZ = pState->basevel.z;
		pIo->gravityScale = pState->gravityScale;
		pIo->landed = pState->lastLanded;
		pIo->landedVz = pState->landedVelZ;
		pIo->useStashed = pState->useStashed;
		pIo->stashedUntilFrac = pState->stashedUntilFrac;

		Split_t Splits[72];
		for ( Split_t& Split : Splits )
		{
			Split.when = 1.0f;
			Split.button = 0;
			Split.pressed = 0;
			Split.fwd = Split.side = Split.pitch = Split.yaw = 0.0f;
		}

		const int nSplits = BuildSplits( pCmd , pIo , reinterpret_cast<const JumpVars_t*>( &pMv->jgravity ) , Splits );
		for ( Step_t& Step : pSteps->s )
		{
			Step.start = 0.0f;
			Step.end = 1.0f;
			Step.dt = 0.0f;
			Step.pitch = Step.yaw = Step.fwd = Step.side = 0.0f;
			Step.up = 0.0f;
			Step.held = Step.pressed = Step.released = 0;
			Step.roll = 0.0f;
			Step.tick = 0;
		}

		const int nSteps = BuildSteps( Splits , nSplits , &pCmd->pitch , pIo , pMv->subtickangles != 0 , pSteps->s );
		pSteps->count = nSteps;
		if ( nSteps <= 0 )
			return false;

		pState->velocity = Start;
		return true;
	}

	// 0xb58910: the steps of the tick ( the record of what they touched ) , then the command state of the next tick
	auto RunSteps( TraceCtx_t* pCtx , MoveVars_t* pMv , State_t* pState , const Cmd_t* pCmd , Io_t* pIo , TickRec_t* pRec , Steps_t* pSteps , bool bStopOnHit ) -> bool
	{
		const int nSteps = pSteps->count;
		for ( int i = 0; i < nSteps; ++i )
		{
			Step_t* pStep = &pSteps->s[i];
			StepInfo_t Info;
			std::memset( &Info , 0 , sizeof( Info ) );
			Info.kind = 45;
			Info.hitFraction = 1.0f;
			Info.hitF64 = -1;
			Info.stopOnHit = pRec ? ( pRec->stopOnHit != 0 ) : bStopOnHit;
			if ( pRec && pRec->cb )
				pRec->cb( pRec->cbUser , pStep , pState );

			if ( !MoveStep( pCtx , pMv , pState , pStep , &Info ) )
			{
				if ( pRec && Info.stuck )
				{
					pRec->stuckContact = Info.stuckContact;
					pRec->stuckDelta = Info.stuckDelta;
					pRec->stuckOffset = Info.stuckOffset;
					pRec->stuck = 1;
				}

				return false;
			}

			if ( Info.jumped )
				pIo->stashWhen = Info.jumpTime;

			if ( !pRec )
				continue;

			if ( Info.jumped && pRec->jumpStart < 0.0f )
				pRec->jumpStart = pStep->start;

			if ( pRec->airStart < 0.0f && ( pState->flags & 1 ) == 0 )
				pRec->airStart = pStep->end;

			pRec->traces += Info.traces;
			pRec->planes += Info.planes;
			++pRec->steps;
			if ( Info.landed )
				pRec->landed = 1;

			if ( Info.touchedStand )
				pRec->touchedStand = 1;

			if ( Info.touched )
				pRec->normal = Info.normal;

			if ( Info.wall )
			{
				pRec->wallNormal = Info.wallNormal;
				pRec->wall = 1;
			}

			if ( Info.touched && !pRec->hit )
			{
				pRec->hitNormal = Info.hitNormal;
				pRec->hitFraction = Info.hitFraction;
				pRec->hitF64 = Info.hitF64;
				pRec->hitF56 = Info.hitF56;
				pRec->hitStartsolid = Info.hitStartsolid;
				pRec->contact = Info.contact;
				pRec->delta = Info.delta;
				pRec->hullOffset = Info.hullOffset;
				pRec->hit = 1;
			}

			if ( Info.crease )
			{
				pRec->crease = 1;
				pRec->plane1 = Info.plane1;
				pRec->plane2 = Info.plane2;
				pRec->creaseDir = Info.creaseDir;
			}

			if ( pRec->recSteps < 6 )
			{
				RecStep_t& Rec = pRec->rec[pRec->recSteps++];
				Rec.start = pStep->start;
				Rec.end = pStep->end;
				Rec.originZ = pState->origin.z;
				Rec.velocityZ = pState->velocity.z;
				Rec.speed = Length2D( pState->velocity.x , pState->velocity.y );
				Rec.onGround = pState->flags & 1;
				Rec.ducked = pState->ducked;
				Rec.walked = Info.walked;
				Rec.wasGround = Info.wasGround;
				Rec.isGround = Info.isGround;
				Rec.kind = Info.kind;
				Rec.normalZ = Info.touched ? Info.normal.z : 0.0f;
				if ( Info.touched )
				{
					Rec.normal = Info.normal;
					Rec.hitNormal = Info.hitNormal;
				}

				Rec.entity = Info.entity;
				Rec.traces = Info.traces;
			}
		}

		if ( nSteps > 0 )
		{
			const Step_t& Last = pSteps->s[nSteps - 1];
			pIo->lastImpulses = { Last.fwd , Last.side , Last.up };
		}

		pState->fallVelocity = Neg( pState->velocity.z );
		pState->useStashed = pState->stashChanged;

		const float flStash = pIo->stashWhen;
		if ( flStash != 0.0f )
		{
			if ( TimeToTick( flStash ).tick <= pIo->tick )
				pIo->stashWhen = 0.0f;
		}

		// The buttons of the next tick: the command's , pressed / released only on a change
		static constexpr uint8_t Table[16] = { 0 , 2 , 3 , 1 , 4 , 2 , 3 , 5 , 4 , 6 , 7 , 5 , 4 , 6 , 7 , 5 };
		const uint64_t nOld = pIo->buttons[0];
		const uint64_t nCmdHeld = pCmd->buttons[0];
		const uint64_t nCmdPressed = pCmd->buttons[1];
		const uint64_t nCmdReleased = pCmd->buttons[2];
		uint64_t nAll = nCmdReleased | nCmdPressed | nCmdHeld | nOld;
		uint64_t nHeld = 0 , nPressed = 0 , nReleased = 0;
		while ( nAll )
		{
			const uint64_t nBit = nAll & ( 0 - nAll );
			nAll &= nAll - 1;
			const uint32_t nIndex = ( ( nBit & nCmdPressed ) ? 2u : 0u ) | ( ( nBit & nCmdReleased ) ? 4u : 0u ) | ( ( nBit & nCmdHeld ) ? 1u : 0u );
			const uint8_t nNext = Table[2 * nIndex + ( ( nBit & nOld ) ? 1 : 0 )];
			if ( nNext & 1 )
				nHeld |= nBit;
			if ( nNext & 2 )
				nPressed |= nBit;
			if ( nNext & 4 )
				nReleased |= nBit;
		}

		pIo->buttons[0] = nHeld;
		pIo->buttons[1] = nPressed;
		pIo->buttons[2] = nReleased;
		std::memcpy( &pIo->cmdMove.x , &pCmd->f8 , 4 );
		std::memcpy( &pIo->cmdMove.y , &pCmd->f12 , 4 );
		std::memcpy( &pIo->cmdMove.z , &pCmd->f16 , 4 );
		++pIo->tickbase;
		++pIo->tick;
		return true;
	}

	// 0xb060c0
	auto ParseCmd( const CmdIn_t* pIn , Cmd_t* pOut ) -> bool
	{
		if ( static_cast<uint32_t>( pIn->count ) > 0x20 )
			return false;

		std::memset( pOut , 0 , sizeof( Cmd_t ) );
		pOut->pitch = pIn->pitch;
		pOut->yaw = pIn->yaw;
		pOut->f8 = pIn->f0;
		pOut->f12 = pIn->f4;
		pOut->f16 = pIn->f16;
		pOut->buttons[0] = pIn->buttons[0];
		pOut->buttons[1] = pIn->buttons[1];
		pOut->buttons[2] = pIn->buttons[2];
		pOut->count = pIn->count;
		for ( int i = 0; i < pIn->count; ++i )
		{
			const CmdInEntry_t& In = pIn->e[i];
			CmdEntry_t& Out = pOut->e[i];
			Out.flags = ( In.hasPitch ? 0x20 : 0 ) | ( In.button ? 7 : 4 ) | ( In.hasFwd ? 8 : 0 ) | ( In.hasSide ? 0x10 : 0 ) | ( In.hasYaw ? 0x40 : 0 );
			Out.when = In.when;
			Out.button = In.button;
			Out.pressed = In.pressed;
			Out.fwd = In.fwd;
			Out.side = In.side;
			Out.dpitch = In.dpitch;
			Out.dyaw = In.dyaw;
		}

		return true;
	}

	// 0xb04850: the subtick moves in order , the keys single buttons , the move within 2
	auto CheckCmd( const Cmd_t* pCmd , const Io_t* pIo ) -> bool
	{
		const int nCount = pCmd->count;
		if ( static_cast<uint32_t>( nCount ) > 0x20 )
			return false;

		float flFwd = pIo->lastImpulses.x;
		float flSide = pIo->lastImpulses.y;
		float flLast = 0.0f;
		for ( int i = 0; i < nCount; ++i )
		{
			const CmdEntry_t& Entry = pCmd->e[i];
			const float flWhen = ( Entry.flags & 4 ) ? Entry.when : 0.0f;
			if ( !Finite( flWhen ) || flLast > flWhen || flWhen > 1.0f )
				return false;

			flLast = flWhen;
			const uint64_t nButton = Entry.button;
			if ( ( Entry.flags & 1 ) && nButton )
			{
				if ( ( ( nButton - 1 ) & nButton ) != 0 || ( nButton & 0xE1F ) == 0 )
					return false;

				float flDelta = ( nButton == 8 || nButton == 512 ) ? 1.0f : -1.0f;
				if ( ( Entry.flags & 2 ) == 0 || !Entry.pressed )
					flDelta = Neg( flDelta );

				if ( ( ( nButton - 8 ) & ~8ull ) == 0 )
					flFwd = flFwd + flDelta;
				if ( ( ( nButton - 512 ) & ~512ull ) == 0 )
					flSide = flSide + flDelta;
			}
			else
			{
				if ( Entry.flags & 8 )
					flFwd = flFwd + Entry.fwd;
				if ( Entry.flags & 0x10 )
					flSide = flSide + Entry.side;
			}

			if ( !Finite( flFwd ) || !Finite( flSide ) || std::fabs( flFwd ) > 2.0f || std::fabs( flSide ) > 2.0f )
				return false;
		}

		return true;
	}

	// 0xb06240
	auto SimTick( TraceCtx_t* pCtx , MoveVars_t* pMv , const State_t* pState , const CmdIn_t* pCmd , State_t* pOut , TickRec_t* pRec ) -> bool
	{
		if ( !pState->valid || pCtx->abort )
			return false;

		Cmd_t Cmd;
		std::memset( &Cmd , 0 , sizeof( Cmd ) );
		if ( !ParseCmd( pCmd , &Cmd ) )
			return false;

		State_t State;
		std::memcpy( &State , pState , 297 );
		if ( !CheckCmd( &Cmd , State.Io() ) )
			return false;

		TickRec_t Rec;
		std::memset( &Rec , 0 , sizeof( Rec ) );
		Rec.airStart = -1.0f;
		Rec.jumpStart = -1.0f;

		Steps_t Steps;
		if ( !PreTick( pMv , &State , &Cmd , State.Io() , &Steps ) || !RunSteps( pCtx , pMv , &State , &Cmd , State.Io() , &Rec , &Steps , Rec.stopOnHit != 0 ) ||
		     pCtx->abort )
			return false;

		// The state still finite
		if ( !State.valid || !Finite( State.origin.x ) || !Finite( State.origin.y ) || !Finite( State.origin.z ) || !Finite( State.velocity.x ) ||
		     !Finite( State.velocity.y ) || !Finite( State.velocity.z ) )
			return false;

		State.tick = State.tick2;
		std::memcpy( pOut , &State , 297 );
		if ( pRec )
			std::memcpy( pRec , &Rec , sizeof( TickRec_t ) );

		return true;
	}
}
