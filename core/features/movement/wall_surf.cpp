#include "wall_surf.h"

#include "solace_plan.h"
#include "mori_shared/command.h"
#include "mori_shared/native.h"
#include "mori_shared/physics.h"
#include "../../config/variables.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#undef min
#undef max

namespace phys   = mori::movement::shared::physics;
namespace shared = mori::movement::shared;

namespace
{
	constexpr float k_skin_margin = 0.03125f;
	constexpr float k_safe_margin = 0.02734375f; // 7/256
	constexpr float k_tick_dt     = 0.015625f;   // 1/64
	constexpr int   k_max_traces  = 8192;
	constexpr double k_budget_ms  = 4.5;

	enum SurfKind : uint8_t
	{
		surf_none = 0,
		surf_leg  = 1,
		surf_head = 2,
	};

	struct CachedTrace
	{
		phys::Vec_t   start{ };
		phys::Vec_t   end{ };
		phys::Hull_t  hull{ };
		phys::Trace_t result{ };
		float         friction = 1.f;
		bool          used     = false;
	};

	struct TraceHost
	{
		void* pawn     = nullptr;
		void* movement = nullptr;
		int   traces   = 0;
		int   limit    = k_max_traces;
		alignas( 16 ) std::array< std::byte, 0x48 > filter{ };
		std::array< CachedTrace, 512 > cache{ };
		uint32_t cacheWrite = 0;
	};

	bool __fastcall SimTraceHull( void* user, const phys::Vec_t* start, const phys::Vec_t* end, const phys::Hull_t* hull, phys::Trace_t* out, float* friction )
	{
		auto* host = static_cast< TraceHost* >( user );
		if ( !host || !host->movement || !host->pawn || !start || !end || !hull || !out )
			return false;

		for ( const auto& c : host->cache )
		{
			if ( !c.used )
				continue;
			if ( c.start.x == start->x && c.start.y == start->y && c.start.z == start->z &&
			     c.end.x == end->x && c.end.y == end->y && c.end.z == end->z &&
			     c.hull.mins.x == hull->mins.x && c.hull.mins.y == hull->mins.y && c.hull.mins.z == hull->mins.z &&
			     c.hull.maxs.x == hull->maxs.x && c.hull.maxs.y == hull->maxs.y && c.hull.maxs.z == hull->maxs.z )
			{
				*out = c.result;
				if ( friction )
					*friction = c.friction;
				return true;
			}
		}

		if ( ++host->traces > host->limit )
			return false;

		const auto& api = shared::trace_api( );
		if ( !api.ready( ) )
			return false;

		float surfFriction = 1.f;
		__try {
			if ( *reinterpret_cast< void** >( static_cast< char* >( host->movement ) + 0x38 ) != host->pawn )
				return false;

			alignas( 16 ) unsigned char raw[ 0x110 ]{ };
			api.hull( static_cast< char* >( host->movement ) + api.context, raw, start, end, hull, host->filter.data( ) );

			std::memcpy( &out->end, raw + 0x84, 12 );
			std::memcpy( &out->normal, raw + 0x90, 12 );
			std::memcpy( &out->fraction, raw + 0xac, 4 );
			out->startsolid = raw[ 0xbb ];
			std::memcpy( &out->entity, raw + 8, 8 );
			out->f64 = -1;

			const char* surface = nullptr;
			std::memcpy( &surface, raw, 8 );
			if ( surface && !shared::copy( const_cast< char* >( surface ) + 0x28, &surfFriction, 4 ) )
				return false;

			for ( float v : { out->end.x, out->end.y, out->end.z, out->normal.x, out->normal.y, out->normal.z, out->fraction, surfFriction } )
			{
				if ( !std::isfinite( v ) )
					return false;
			}
			if ( out->fraction < 0.f || out->fraction > 1.f || surfFriction < 0.f )
				return false;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}

		if ( friction )
			*friction = surfFriction;

		auto& slot    = host->cache[ host->cacheWrite++ % host->cache.size( ) ];
		slot.start    = *start;
		slot.end      = *end;
		slot.hull     = *hull;
		slot.result   = *out;
		slot.friction = surfFriction;
		slot.used     = true;
		return true;
	}

	void __fastcall SimSinCos( float radians, float* s, float* c )
	{
		*s = std::sinf( radians );
		*c = std::cosf( radians );
	}

	bool BuildTraceHost( TraceHost& host, C_CSPlayerPawn* pawn, void* movement )
	{
		const auto& api = shared::trace_api( );
		if ( !api.ready( ) || !pawn || !movement )
			return false;

		host.pawn       = pawn;
		host.movement   = movement;
		host.traces     = 0;
		host.limit      = k_max_traces;
		host.cacheWrite = 0;

		__try {
			const auto mask = api.mask( movement );
			if ( !mask )
				return false;
			api.filter( host.filter.data( ), pawn, mask, 11 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	float WrapYaw( float yaw )
	{
		if ( !std::isfinite( yaw ) )
			return 0.f;
		yaw = std::remainderf( yaw, 360.f );
		if ( yaw > 180.f )
			yaw -= 360.f;
		if ( yaw < -180.f )
			yaw += 360.f;
		return yaw;
	}

	float Length2D( const phys::Vec_t& v )
	{
		return std::sqrtf( v.x * v.x + v.y * v.y );
	}

	phys::Hull_t HullFor( const phys::MoveVars_t& mv, bool ducked )
	{
		return ducked ? mv.hullDuck : mv.hullStand;
	}

	// Capture only non-owned buttons & pitch deltas into original CmdIn_t so shared::transition_command always passes CheckCmd
	phys::CmdIn_t OriginalBaseFromUserCmd( const CUserCmd* cmd, float fallbackYaw, float fallbackPitch )
	{
		phys::CmdIn_t in{ };
		const CBaseUserCmdPB* base = cmd ? cmd->CSGOUserCmd.BaseUserCmd : nullptr;
		in.yaw                     = ( base && base->ViewAngles ) ? base->ViewAngles->Angle.y : fallbackYaw;
		in.pitch                   = ( base && base->ViewAngles ) ? base->ViewAngles->Angle.x : fallbackPitch;
		if ( !base || !cmd )
			return in;

		in.f0           = std::bit_cast< int32_t >( base->ForwardMove );
		in.f4           = std::bit_cast< int32_t >( base->SideMove );
		in.f16          = std::bit_cast< int32_t >( base->UpMove );
		in.buttons[ 0 ] = cmd->ButtonState.Value;
		in.buttons[ 1 ] = cmd->ButtonState.ValueChanged;
		in.buttons[ 2 ] = cmd->ButtonState.ValueScroll;

		const int n = std::min< int >( base->SubtickMoves.nCurrentSize, 64 );
		for ( int i = 0; i < n; ++i )
		{
			const CSubtickMoveStep* s = shared::step_at( const_cast< CBaseUserCmdPB* >( base ), i );
			if ( !s )
				break;
			const bool     hasPitch = ( s->HasBits & MOVESTEP_BITS_ANALOG_PITCH_DELTA ) != 0;
			const uint64_t btn      = ( s->HasBits & MOVESTEP_BITS_BUTTON ) ? ( s->Buttons & ~0x61cull ) : 0ull;
			if ( !btn && !hasPitch )
				continue;
			if ( in.count >= 24 )
				break;
			auto& e   = in.e[ in.count ];
			e.button  = btn;
			e.pressed = ( s->HasBits & MOVESTEP_BITS_PRESSED ) && s->Pressed ? 1 : 0;
			e.when    = ( s->HasBits & MOVESTEP_BITS_WHEN ) ? std::clamp( s->When, 0.f, 1.f ) : 0.f;
			if ( hasPitch )
			{
				e.hasPitch = 1;
				e.dpitch   = s->AnalogPitchDelta;
			}
			in.order[ in.count ] = in.count;
			++in.count;
		}
		return in;
	}

	phys::CmdIn_t MakeMoveCmd( const phys::State_t& start, const phys::CmdIn_t& original, float moveYaw, float forward, float side, bool ownDuck, bool holdDuck, bool accelSplit, float splitWhen, float tx, float ty, float nx, float ny )
	{
		constexpr uint64_t moveMask = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
		uint64_t desired            = start.buttons[ 0 ] & ~moveMask;
		if ( side > 0.1f )
			desired |= IN_MOVELEFT;
		else if ( side < -0.1f )
			desired |= IN_MOVERIGHT;
		if ( forward > 0.1f )
			desired |= IN_FORWARD;
		else if ( forward < -0.1f )
			desired |= IN_BACK;

		if ( ownDuck )
		{
			if ( holdDuck )
				desired |= IN_DUCK;
			else
				desired &= ~IN_DUCK;
		}

		phys::CmdIn_t cmd = shared::transition_command( start, original, moveYaw, std::clamp( forward, -1.f, 1.f ), std::clamp( side, -1.f, 1.f ), desired );
		if ( !accelSplit || cmd.count < 0 || cmd.count >= 30 )
			return cmd;

		// After the catch slice [0 .. splitWhen], steer tangentially with slight inward pressure (-normal) so we don't drift off the wall.
		const float pushX    = tx - nx * 0.04f;
		const float pushY    = ty - ny * 0.04f;
		const float wishYaw  = std::atan2f( pushY, pushX ) * MovementInternal::RAD_TO_DEG;
		const float stepYaw  = ( side >= 0.f ) ? WrapYaw( wishYaw - 90.f ) : WrapYaw( wishYaw + 90.f );
		const float splitDy  = WrapYaw( stepYaw - moveYaw );
		if ( std::fabsf( splitDy ) <= 0.05f )
			return cmd;

		int closingIdx = -1;
		for ( int i = cmd.count - 1; i >= 0; --i )
		{
			if ( cmd.e[ i ].when >= 0.999f && cmd.e[ i ].hasYaw && !cmd.e[ i ].button )
			{
				closingIdx = i;
				break;
			}
		}
		if ( closingIdx < 0 )
			return cmd;

		cmd.e[ closingIdx ].dyaw = WrapYaw( cmd.e[ closingIdx ].dyaw + splitDy );

		phys::CmdInEntry_t step{ };
		step.when   = std::clamp( splitWhen, 1.f / 64.f, 63.f / 64.f );
		step.hasYaw = 1;
		step.dyaw   = 0.f;

		cmd.e[ cmd.count ]     = step;
		cmd.order[ cmd.count ] = cmd.count;
		++cmd.count;

		for ( int i = 1; i < cmd.count; ++i )
		{
			auto e = cmd.e[ i ];
			int  j = i;
			while ( j > 0 && cmd.e[ j - 1 ].when > e.when )
			{
				cmd.e[ j ] = cmd.e[ j - 1 ];
				--j;
			}
			cmd.e[ j ] = e;
		}
		return cmd;
	}

	// CS2 AirMove adds ONLY half of flAccel before TryMove (HalfAccel) and halves surfaceFriction to 0.25 while rising.
	bool ApproachMove( const phys::MoveVars_t& mv, const phys::State_t& state, float nx, float ny, float tx, float ty, double deltaVn, float refYaw, float& outYaw, float& outSide )
	{
		const double cap         = std::min( static_cast< double >( mv.airmaxwish ), static_cast< double >( state.maxspeed > 1.f ? state.maxspeed : mv.maxspeed ) );
		const double effFriction = ( state.velocity.z > 0.f ) ? 0.25 : std::max( static_cast< double >( state.surfaceFriction ), 0.01 );
		const double accel       = 0.5 * static_cast< double >( mv.airaccelerate ) * cap * k_tick_dt * effFriction;
		if ( !std::isfinite( deltaVn ) || accel <= 1e-6 )
			return false;

		const double wanted = std::fabs( deltaVn );
		if ( wanted < 1e-4 )
		{
			// Zero normal push: accelerate straight along tangent (tx, ty)
			const float tanYaw = std::atan2f( ty, tx ) * MovementInternal::RAD_TO_DEG;
			const float yawL   = WrapYaw( tanYaw - 90.f );
			const float yawR   = WrapYaw( tanYaw + 90.f );
			if ( std::fabsf( WrapYaw( yawL - refYaw ) ) <= std::fabsf( WrapYaw( yawR - refYaw ) ) )
			{
				outYaw  = yawL;
				outSide = 1.f;
			}
			else
			{
				outYaw  = yawR;
				outSide = -1.f;
			}
			return true;
		}

		// Sign along normal: +deltaVn wants movement INTO wall (-nx, -ny); -deltaVn wants AWAY (+nx, +ny)
		const double sign = ( deltaVn > 0.0 ) ? -1.0 : 1.0;

		auto available = [ & ]( double angle ) -> double {
			const double c  = std::cos( angle );
			const double s  = std::sin( angle );
			const double dx = nx * sign * c + tx * s;
			const double dy = ny * sign * c + ty * s;
			return std::min( accel, std::max( cap - ( state.velocity.x * dx + state.velocity.y * dy ), 0.0 ) );
		};

		double dx = 0.0;
		double dy = 0.0;

		const double maxNormal = available( 0.0 );
		if ( wanted >= maxNormal )
		{
			dx = nx * sign;
			dy = ny * sign;
		}
		else
		{
			constexpr double kHalfPi = 1.5707963267948966;
			int              k       = 0;
			double           hi      = -1.0;
			for ( ; k < 48; ++k )
			{
				const double a = static_cast< double >( k + 1 ) * kHalfPi / 48.0;
				if ( std::cos( a ) * available( a ) <= wanted )
				{
					hi = a;
					break;
				}
			}

			if ( hi < 0.0 )
			{
				dx = tx;
				dy = ty;
			}
			else
			{
				double lo = static_cast< double >( k ) * kHalfPi / 48.0;
				for ( int it = 0; it < 28; ++it )
				{
					const double mid = 0.5 * ( lo + hi );
					if ( std::cos( mid ) * available( mid ) > wanted )
						lo = mid;
					else
						hi = mid;
				}
				const double a = 0.5 * ( lo + hi );
				dx             = nx * sign * std::cos( a ) + tx * std::sin( a );
				dy             = ny * sign * std::cos( a ) + ty * std::sin( a );
			}
		}

		const float wishYaw = static_cast< float >( std::atan2( dy, dx ) ) * MovementInternal::RAD_TO_DEG;
		const float yawL    = WrapYaw( wishYaw - 90.f );
		const float yawR    = WrapYaw( wishYaw + 90.f );
		if ( std::fabsf( WrapYaw( yawL - refYaw ) ) <= std::fabsf( WrapYaw( yawR - refYaw ) ) )
		{
			outYaw  = yawL;
			outSide = 1.f;
		}
		else
		{
			outYaw  = yawR;
			outSide = -1.f;
		}
		return true;
	}

	struct WallCandidate
	{
		float       nx      = 0.f;
		float       ny      = 0.f;
		float       gap     = 999.f;
		phys::Vec_t hitPos{ };
		bool        hasLeg  = false;
		bool        hasHead = false;
	};

	void CollectWallCandidates( phys::TraceCtx_t& ctx, const phys::MoveVars_t& mv, const phys::State_t& state, bool allowDuck, float reachDist, std::vector< WallCandidate >& outWalls, const WallCandidate* locked )
	{
		outWalls.clear( );
		const phys::Hull_t fullHull  = HullFor( mv, state.ducked != 0 );
		const float        fullH     = fullHull.maxs.z - fullHull.mins.z;
		const float        duckH     = mv.hullDuck.maxs.z - mv.hullDuck.mins.z;

		const phys::Hull_t legSlice  = { { fullHull.mins.x, fullHull.mins.y, 0.f }, { fullHull.maxs.x, fullHull.maxs.y, 18.f } };
		const phys::Hull_t headSlice = { { fullHull.mins.x, fullHull.mins.y, fullH - 18.f }, { fullHull.maxs.x, fullHull.maxs.y, fullH + 6.f } };
		const phys::Hull_t duckHead  = { { mv.hullDuck.mins.x, mv.hullDuck.mins.y, duckH - 18.f }, { mv.hullDuck.maxs.x, mv.hullDuck.maxs.y, duckH + 6.f } };

		auto addWall = [ & ]( float nx, float ny, float gap, const phys::Vec_t& hit, bool leg, bool head ) {
			const float len = std::sqrtf( nx * nx + ny * ny );
			if ( len < 0.5f )
				return;
			nx /= len;
			ny /= len;

			for ( auto& w : outWalls )
			{
				if ( w.nx * nx + w.ny * ny > 0.96f )
				{
					if ( gap < w.gap )
					{
						w.gap    = gap;
						w.hitPos = hit;
					}
					w.hasLeg  = w.hasLeg || leg;
					w.hasHead = w.hasHead || head;
					return;
				}
			}
			outWalls.push_back( { nx, ny, gap, hit, leg, head } );
		};

		auto sweepHull = [ & ]( const phys::Hull_t& hull, float zOffset, float dx, float dy, float dist, bool markLeg, bool markHead ) {
			ctx.abort = 0;
			phys::Trace_t tr{ };
			const phys::Vec_t start{ state.origin.x, state.origin.y, state.origin.z + zOffset };
			const phys::Vec_t end{ start.x + dx * dist, start.y + dy * dist, start.z };
			if ( !phys::TraceHull( &ctx, &start, &end, &hull, &tr, nullptr ) )
				return;
			if ( tr.fraction < 1.f && !tr.startsolid &&
			     ( std::fabsf( tr.normal.z ) < mv.standable || ( tr.normal.z < -0.05f && std::hypot( tr.normal.x, tr.normal.y ) > 0.1f ) ) )
			{
				const float gap = tr.fraction * dist;
				addWall( tr.normal.x, tr.normal.y, gap, tr.end, markLeg, markHead );
			}
		};

		auto probeDir = [ & ]( float dx, float dy, float dist ) {
			sweepHull( fullHull, 0.f, dx, dy, dist, true, true );
			sweepHull( legSlice, 0.f, dx, dy, dist, true, false );
			if ( state.velocity.z < -2.f )
				sweepHull( legSlice, -6.f, dx, dy, dist, true, false );
			sweepHull( headSlice, 0.f, dx, dy, dist, false, true );
			if ( allowDuck && state.ducked == 0 )
				sweepHull( duckHead, 0.f, dx, dy, dist, false, true );
		};

		if ( locked && ( locked->nx * locked->nx + locked->ny * locked->ny ) > 0.5f )
		{
			probeDir( -locked->nx, -locked->ny, reachDist );
		}

		for ( int i = 0; i < 16; ++i )
		{
			const float ang = ( static_cast< float >( i ) / 16.f ) * ( 2.f * MovementInternal::PI_F );
			probeDir( std::cosf( ang ), std::sinf( ang ), reachDist );
		}

		// Probe directly upward for angled ceilings / undersides when head-surfing
		auto probeUp = [ & ]( const phys::Hull_t& hull ) {
			ctx.abort = 0;
			phys::Trace_t tr{ };
			const phys::Vec_t start{ state.origin.x, state.origin.y, state.origin.z };
			const phys::Vec_t end{ state.origin.x, state.origin.y, state.origin.z + 16.f };
			if ( phys::TraceHull( &ctx, &start, &end, &hull, &tr, nullptr ) && tr.fraction < 1.f && !tr.startsolid &&
			     tr.normal.z < -0.05f && std::hypot( tr.normal.x, tr.normal.y ) > 0.1f )
			{
				addWall( tr.normal.x, tr.normal.y, tr.fraction * 16.f, tr.end, false, true );
			}
		};
		probeUp( fullHull );
		if ( allowDuck && state.ducked == 0 )
			probeUp( mv.hullDuck );
	}

	uint8_t ClassifyCatchZone( phys::TraceCtx_t& ctx, const phys::MoveVars_t& mv, const phys::State_t& after, const phys::TickRec_t& rec, const WallCandidate& w, bool wantHead, bool wantLeg )
	{
		const phys::Hull_t hull   = HullFor( mv, after.ducked != 0 );
		const float        height = hull.maxs.z - hull.mins.z;

		if ( rec.hit )
		{
			if ( rec.hitNormal.z < -0.05f )
				return surf_head;
			if ( rec.hitNormal.z > 0.05f )
				return surf_leg;
		}

		// Thin horizontal slices at bottom vs top of hull to see whether ledge/lip sits at feet or head
		phys::Hull_t legSlice{ { hull.mins.x, hull.mins.y, 0.f }, { hull.maxs.x, hull.maxs.y, 8.f } };
		phys::Hull_t headSlice{ { hull.mins.x, hull.mins.y, height - 8.f }, { hull.maxs.x, hull.maxs.y, height + 0.5f } };

		const phys::Vec_t legFrom{ after.origin.x - w.nx * 0.25f, after.origin.y - w.ny * 0.25f, after.origin.z + 0.5f };
		const phys::Vec_t legTo{ legFrom.x, legFrom.y, after.origin.z - 0.5f };

		const phys::Vec_t headFrom{ after.origin.x - w.nx * 0.25f, after.origin.y - w.ny * 0.25f, after.origin.z - 0.5f };
		const phys::Vec_t headTo{ headFrom.x, headFrom.y, after.origin.z + 0.5f };

		ctx.abort = 0;
		phys::Trace_t trLeg{ };
		bool          hitLeg = phys::TraceHull( &ctx, &legFrom, &legTo, &legSlice, &trLeg, nullptr ) && trLeg.fraction < 1.f && !trLeg.startsolid;

		ctx.abort = 0;
		phys::Trace_t trHead{ };
		bool          hitHead = phys::TraceHull( &ctx, &headFrom, &headTo, &headSlice, &trHead, nullptr ) && trHead.fraction < 1.f && !trHead.startsolid;

		if ( hitHead && !hitLeg )
			return surf_head;
		if ( hitLeg && !hitHead )
			return surf_leg;
		// Full-wall seam or diagonal edge: honor the mode the user explicitly requested when geometry spans that zone.
		if ( wantHead && !wantLeg && w.hasHead )
			return surf_head;
		if ( wantLeg && !wantHead && w.hasLeg )
			return surf_leg;
		if ( w.hasHead && !w.hasLeg )
			return surf_head;
		return surf_leg;
	}

	struct SolvedPlan
	{
		bool          valid      = false;
		uint8_t       kind       = surf_none;
		bool          isAssist   = false;
		bool          duckHeld   = false;
		float         yaw        = 0.f;
		float         side       = 0.f;
		float         nx         = 0.f;
		float         ny         = 0.f;
		phys::Vec_t   hitPos{ };
		float         tangentSpd = 0.f;
		phys::CmdIn_t cmd{ };
		phys::State_t predicted{ };
	};

	struct WallSurfRuntime
	{
		bool          active     = false;
		uint8_t       kind       = surf_none;
		bool          isAssist   = false;
		uint32_t      command    = 0;
		unsigned      actor      = 0;
		bool          haveWall   = false;
		WallCandidate lastWall{ };
		int           heldTicks  = 0;
		int           idleTicks  = 100;
		phys::CmdIn_t writtenCmd{ };
		phys::Vec_t   visOrigin{ };
		phys::Vec_t   visNormal{ };
		phys::Vec_t   visVel{ };
		ULONGLONG     drawUntil  = 0;
		ULONGLONG     diagLogAt  = 0;
	};

	WallSurfRuntime g_state;
}

namespace MovementInternal
{
	bool WallSurfActive   = false;
	bool WallSurfHeadMode = false;

	void ResetWallSurf( )
	{
		g_state          = WallSurfRuntime{ };
		WallSurfActive   = false;
		WallSurfHeadMode = false;
	}

	void WallSurf( CUserCmd* pCommand, const PreState& pre )
	{
		WallSurfActive   = false;
		WallSurfHeadMode = false;

		const bool wantLeg  = Variables::Misc::LegSurf && Variables::Misc::LegSurfKey.IsActive( );
		const bool wantHead = Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive( ) && Variables::Misc::HeadSurfMode == 0;

		if ( !( wantLeg || wantHead ) || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd )
		{
			ResetWallSurf( );
			return;
		}

		if ( EdgeBugActive || PixelSurfActive || PixelRecodeActive || TextureBugActive || RiseBugActive || EdgeAssistMoves( pCommand->CommandNumber ) )
		{
			ResetWallSurf( );
			return;
		}

		C_CSPlayerPawn*      pPawn       = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		if ( !pPawn || !pController || !pPawn->IsEntityAlive( ) || pre.OnGround )
		{
			g_state.active    = false;
			g_state.haveWall  = false;
			g_state.heldTicks = 0;
			g_state.idleTicks = std::min( g_state.idleTicks + 1, 1000 );
			return;
		}

		const uintptr_t servicesPtr = SolacePort::Read< uintptr_t >( reinterpret_cast< uintptr_t >( pPawn ), SolacePort::Field( "C_BasePlayerPawn", "m_pMovementServices" ), 0 );
		if ( !servicesPtr )
		{
			ResetWallSurf( );
			return;
		}

		void*          movement = reinterpret_cast< void* >( servicesPtr );
		const unsigned actor    = static_cast< unsigned >( reinterpret_cast< uintptr_t >( pPawn ) ^ ( reinterpret_cast< uintptr_t >( pPawn ) >> 32 ) );

		if ( g_state.actor != actor )
		{
			ResetWallSurf( );
			g_state.actor = actor;
		}

		phys::State_t            root{ };
		phys::MoveVars_t         mv{ };
		std::vector< CUserCmd* > before;
		const char*              missing = nullptr;
		if ( !shared::capture_reference( pCommand, pController, pPawn, movement, actor, pCommand->CommandNumber, root, mv, before, missing ) )
		{
			if ( SolacePort::Every( g_state.diagLogAt, 2000 ) )
				MESSAGE_INFO( "[wallsurf] capture_reference failed: %s", missing ? missing : "unknown" );
			return;
		}

		TraceHost traceHost;
		if ( !BuildTraceHost( traceHost, pPawn, movement ) )
		{
			if ( SolacePort::Every( g_state.diagLogAt, 2000 ) )
				MESSAGE_INFO( "[wallsurf] trace host unavailable" );
			return;
		}

		phys::TraceCtx_t ctx{ };
		ctx.user     = &traceHost;
		ctx.trace    = SimTraceHull;
		ctx.sincos   = SimSinCos;
		ctx.friction = 1.f;

		const float camYaw   = pre.ViewAngles.y;
		const float camPitch = pre.ViewAngles.x;

		// shared::capture_reference already ran CommandStart (which replayed `before`), so `root` is already at this command.
		phys::State_t start = root;

		if ( ( start.flags & FL_ONGROUND ) || !start.valid )
		{
			g_state.active    = false;
			g_state.haveWall  = false;
			g_state.heldTicks = 0;
			g_state.idleTicks = std::min( g_state.idleTicks + 1, 1000 );
			return;
		}

		const auto clockStart = std::chrono::steady_clock::now( );
		auto       elapsedMs  = [ & ]( ) -> double {
			return std::chrono::duration< double, std::milli >( std::chrono::steady_clock::now( ) - clockStart ).count( );
		};

		const phys::CmdIn_t origBase = OriginalBaseFromUserCmd( pCommand, camYaw, camPitch );
		const phys::CmdIn_t freeCmd  = shared::transition_command( start, origBase, origBase.yaw, std::bit_cast< float >( origBase.f0 ), std::bit_cast< float >( origBase.f4 ), origBase.buttons[ 0 ] & 0x61cull );
		phys::State_t       freeEnd{ };
		phys::TickRec_t     freeRec{ };
		ctx.abort = 0;
		if ( !phys::SimTick( &ctx, &mv, &start, &freeCmd, &freeEnd, &freeRec ) || ctx.abort )
		{
			if ( SolacePort::Every( g_state.diagLogAt, 2000 ) )
				MESSAGE_INFO( "[wallsurf] free SimTick failed (abort=%d traces=%d)", int( ctx.abort ), traceHost.traces );
			return;
		}

		const float speedBefore = Length2D( start.velocity );
		const float halfGrav    = 0.5f * mv.gravity * std::max( start.gravityScale, 0.01f ) * k_tick_dt; // ~6.25
		const bool  duckAny     = ( wantLeg && Variables::Misc::LegSurfDuckPose ) || ( wantHead && Variables::Misc::HeadSurfDuckPose );
		const bool  accelAny    = ( wantLeg && Variables::Misc::LegSurfAccel ) || ( wantHead && Variables::Misc::HeadSurfAccel );

		std::vector< WallCandidate > walls;
		CollectWallCandidates( ctx, mv, start, duckAny, 24.f, walls, g_state.haveWall ? &g_state.lastWall : nullptr );

		SolvedPlan best{ };
		float      bestScore = -1e30f;

		auto tryApproach = [ & ]( const WallCandidate& w, double approachDeltaVn, bool ownDuck, bool holdDuck, bool accelSplit, float splitWhen, float tx, float ty ) {
			if ( traceHost.traces > k_max_traces - 64 || elapsedMs( ) > k_budget_ms )
				return;

			float candYaw  = camYaw;
			float candSide = 0.f;
			if ( !ApproachMove( mv, start, w.nx, w.ny, tx, ty, approachDeltaVn, camYaw, candYaw, candSide ) )
				return;

			const phys::CmdIn_t cmd = MakeMoveCmd( start, origBase, candYaw, 0.f, candSide, ownDuck, holdDuck, accelSplit, splitWhen, tx, ty, w.nx, w.ny );
			if ( cmd.count < 0 )
				return;

			ctx.abort = 0;
			phys::State_t   out{ };
			phys::TickRec_t rec{ };
			if ( !phys::SimTick( &ctx, &mv, &start, &cmd, &out, &rec ) || ctx.abort )
				return;

			if ( ( out.flags & FL_ONGROUND ) || out.ground != 0 )
				return;

			// CS2 mid-air surf catch leaves vz near 0 or -halfGrav (-6.25f), clearly above unobstructed gravity drop
			const float freeGravityVz = start.velocity.z - mv.gravity * std::max( start.gravityScale, 0.01f ) * k_tick_dt;
			const bool  caughtVz      = ( start.velocity.z <= 45.f ) && ( out.velocity.z >= -( halfGrav + 2.5f ) ) && ( out.velocity.z > freeGravityVz + 1.5f );
			const bool  caughtDz      = ( out.origin.z > freeEnd.origin.z + 0.03f ) && ( out.velocity.z > freeEnd.velocity.z + 1.5f );
			if ( !( caughtVz || caughtDz ) )
				return;

			const float tanSpeedOut = out.velocity.x * tx + out.velocity.y * ty;
			const float minKeep     = ( speedBefore > 12.f ) ? std::max( speedBefore * 0.85f - 2.f, 0.f ) : -5.f;
			if ( tanSpeedOut < minKeep )
				return;

			uint8_t detectedKind = ClassifyCatchZone( ctx, mv, out, rec, w, wantHead, wantLeg );
			if ( detectedKind == surf_head && !wantHead )
			{
				if ( wantLeg && w.hasLeg )
					detectedKind = surf_leg;
				else
					return;
			}
			if ( detectedKind == surf_leg && !wantLeg )
			{
				if ( wantHead && w.hasHead )
					detectedKind = surf_head;
				else
					return;
			}

			// Verify 1 follow-up tick actually holds the surf (recomputing optimal inward approach from `out`)
			bool nextContinues = false;
			if ( traceHost.traces <= k_max_traces - 32 && elapsedMs( ) <= k_budget_ms )
			{
				const double outClosing = -static_cast< double >( out.velocity.x * w.nx + out.velocity.y * w.ny );
				const double outApp     = ( static_cast< double >( k_safe_margin ) * 1.15 ) * 64.0 - outClosing;
				float        nextYaw    = candYaw;
				float        nextSide   = candSide;
				ApproachMove( mv, out, w.nx, w.ny, tx, ty, outApp, candYaw, nextYaw, nextSide );
				const phys::CmdIn_t holdCmd = MakeMoveCmd( out, origBase, nextYaw, 0.f, nextSide, ownDuck, holdDuck, false, 0.f, tx, ty, w.nx, w.ny );
				ctx.abort = 0;
				phys::State_t   nextOut{ };
				phys::TickRec_t nextRec{ };
				if ( holdCmd.count >= 0 && phys::SimTick( &ctx, &mv, &out, &holdCmd, &nextOut, &nextRec ) && !ctx.abort )
				{
					const float nextFreeVz = out.velocity.z - mv.gravity * std::max( out.gravityScale, 0.01f ) * k_tick_dt;
					nextContinues = !( nextOut.flags & FL_ONGROUND ) && nextOut.ground == 0 &&
					                ( nextOut.velocity.z >= -( halfGrav + 2.5f ) || nextOut.velocity.z > nextFreeVz + 1.5f );
				}
			}

			float score = tanSpeedOut;
			if ( out.velocity.z >= -halfGrav - 0.25f )
				score += 200.f;
			if ( nextContinues )
				score += 400.f;
			if ( detectedKind == g_state.kind && g_state.active )
				score += 40.f;
			if ( accelSplit && nextContinues )
				score += 12.f;

			if ( score > bestScore )
			{
				bestScore       = score;
				best.valid      = true;
				best.kind       = detectedKind;
				best.isAssist   = false;
				best.duckHeld   = holdDuck;
				best.yaw        = candYaw;
				best.side       = candSide;
				best.nx         = w.nx;
				best.ny         = w.ny;
				best.hitPos     = w.hitPos;
				best.tangentSpd = tanSpeedOut;
				best.cmd        = cmd;
				best.predicted  = out;
			}
		};

		for ( const auto& w : walls )
		{
			if ( w.gap > 4.0f || elapsedMs( ) > k_budget_ms )
				continue;

			float tx = -w.ny;
			float ty = w.nx;
			const float dirX = ( speedBefore >= 5.f ) ? start.velocity.x : std::cosf( camYaw * MovementInternal::DEG_TO_RAD );
			const float dirY = ( speedBefore >= 5.f ) ? start.velocity.y : std::sinf( camYaw * MovementInternal::DEG_TO_RAD );
			if ( dirX * tx + dirY * ty < 0.f )
			{
				tx = -tx;
				ty = -ty;
			}

			const double closing = -static_cast< double >( start.velocity.x * w.nx + start.velocity.y * w.ny );
			const bool   curDuck = ( start.buttons[ 0 ] & IN_DUCK ) != 0;

			std::vector< double > approaches;
			approaches.reserve( 24 );
			const double baseGap = std::max< double >( w.gap, 0.002 );
			for ( double factor : { 1.0, 1.15, 1.33, 1.5, 2.0, 0.85, 0.5 } )
				approaches.push_back( baseGap * factor * 64.0 - closing );
			approaches.push_back( ( static_cast< double >( w.gap ) - k_safe_margin ) * 64.0 - closing );
			// Fine CS2 TryMove 1/32 (0.03125) and 7/256 (0.02734) band around current gap
			for ( double offset : { 0.002, 0.008, 0.016, 0.0275, 0.0315, 0.045, -0.016 } )
				approaches.push_back( std::max< double >( w.gap + offset, 0.0 ) * 64.0 - closing );
			for ( double direct : { 0.0, 1.0, 2.5, 5.0, -2.5 } )
				approaches.push_back( direct );

			for ( double app : approaches )
			{
				tryApproach( w, app, false, curDuck, false, 0.f, tx, ty );
				if ( duckAny )
				{
					tryApproach( w, app, true, !curDuck, false, 0.f, tx, ty );
					if ( !curDuck )
						tryApproach( w, app, true, true, false, 0.f, tx, ty );
				}
			}

			// Subtick cuts for wall seams and overhang lips when full-tick approaches didn't find a sustained catch
			if ( ( !best.valid || bestScore < 400.f ) && w.gap <= 0.5f && elapsedMs( ) <= k_budget_ms )
			{
				static constexpr float kCuts[] = { 0.382f, 0.5f, 0.618f, 0.25f, 0.75f };
				const double seamApps[]        = { baseGap * 64.0 - closing, ( baseGap + 0.0315 ) * 64.0 - closing, 2.5, 8.0 };
				for ( float cut : kCuts )
				{
					for ( double app : seamApps )
					{
						tryApproach( w, app, false, curDuck, true, cut, tx, ty );
						if ( duckAny && !curDuck )
							tryApproach( w, app, true, true, true, cut, tx, ty );
					}
				}
			}

			if ( best.valid && accelAny )
			{
				const bool modeAccel = ( best.kind == surf_head ) ? Variables::Misc::HeadSurfAccel : Variables::Misc::LegSurfAccel;
				if ( modeAccel )
				{
					const double app = ( static_cast< double >( w.gap ) - k_safe_margin ) * 64.0 - closing;
					tryApproach( w, app, duckAny, best.duckHeld, true, 4.f / 64.f, tx, ty );
				}
			}
		}

		// Close wall hug / approach while key held next to wall (gap <= 6 u -> glide into 7/256 surf band)
		// or Assist lookahead (up to Max Ticks / Max FOV)
		if ( !best.valid && elapsedMs( ) <= k_budget_ms )
		{
			const bool legAssist  = wantLeg && Variables::Misc::LegSurfAssist && Variables::Misc::LegSurfAssistTicks > 0;
			const bool headAssist = wantHead && Variables::Misc::HeadSurfAssist && Variables::Misc::HeadSurfAssistTicks > 0;

			// 1. Immediate close wall hover (when holding surf key within 6 u of a matching wall, pull into 0.02734375 gap)
			for ( const auto& w : walls )
			{
				if ( w.gap < -0.05f || w.gap > 6.0f )
					continue;
				if ( !( ( wantLeg && w.hasLeg ) || ( wantHead && w.hasHead ) ) )
					continue;

				float tx = -w.ny;
				float ty = w.nx;
				if ( start.velocity.x * tx + start.velocity.y * ty < 0.f )
				{
					tx = -tx;
					ty = -ty;
				}
				const double closing = -static_cast< double >( start.velocity.x * w.nx + start.velocity.y * w.ny );
				const double room    = static_cast< double >( w.gap ) - k_safe_margin;
				const double app     = ( w.gap <= 0.0285f ) ? -closing : ( room * 0.5 * 64.0 - closing );

				float steerYaw  = camYaw;
				float steerSide = 0.f;
				if ( ApproachMove( mv, start, w.nx, w.ny, tx, ty, app, camYaw, steerYaw, steerSide ) )
				{
					const phys::CmdIn_t steerCmd = MakeMoveCmd( start, origBase, steerYaw, 0.f, steerSide, false, ( start.buttons[ 0 ] & IN_DUCK ) != 0, false, 0.f, tx, ty, w.nx, w.ny );
					ctx.abort                    = 0;
					phys::State_t   steerOut{ };
					phys::TickRec_t steerRec{ };
					if ( steerCmd.count >= 0 && phys::SimTick( &ctx, &mv, &start, &steerCmd, &steerOut, &steerRec ) && !ctx.abort && !( steerOut.flags & FL_ONGROUND ) )
					{
						const float tanOut = steerOut.velocity.x * tx + steerOut.velocity.y * ty;
						if ( speedBefore < 12.f || tanOut >= speedBefore * 0.90f - 2.f )
						{
							best.valid     = true;
							best.isAssist  = true;
							best.kind      = ( w.hasHead && wantHead ) ? surf_head : surf_leg;
							best.yaw       = steerYaw;
							best.side      = steerSide;
							best.nx        = w.nx;
							best.ny        = w.ny;
							best.hitPos    = w.hitPos;
							best.cmd       = steerCmd;
							best.predicted = steerOut;
							break;
						}
					}
				}
			}

			// 2. Assist lookahead (Max Ticks / Max FOV)
			if ( !best.valid && ( legAssist || headAssist ) )
			{
				const int   maxTicks = std::clamp( std::max( legAssist ? Variables::Misc::LegSurfAssistTicks : 0, headAssist ? Variables::Misc::HeadSurfAssistTicks : 0 ), 0, 48 );
				const float maxFov   = std::max( legAssist ? Variables::Misc::LegSurfAssistFov : 0.f, headAssist ? Variables::Misc::HeadSurfAssistFov : 0.f );

				phys::State_t sim = start;
				for ( int t = 1; t <= maxTicks; ++t )
				{
					if ( traceHost.traces > k_max_traces - 64 || elapsedMs( ) > k_budget_ms )
						break;

					ctx.abort = 0;
					phys::State_t       simNext{ };
					phys::TickRec_t     simRec{ };
					const phys::CmdIn_t coastCmd = shared::transition_command( sim, origBase, camYaw, 0.f, 0.f, sim.buttons[ 0 ] & IN_DUCK );
					if ( !phys::SimTick( &ctx, &mv, &sim, &coastCmd, &simNext, &simRec ) || ctx.abort || ( simNext.flags & FL_ONGROUND ) )
						break;
					sim = simNext;

					std::vector< WallCandidate > futureWalls;
					CollectWallCandidates( ctx, mv, sim, duckAny, 48.f, futureWalls, nullptr );
					if ( futureWalls.empty( ) )
						continue;

					const float refYaw = ( speedBefore > 20.f ) ? ( std::atan2f( start.velocity.y, start.velocity.x ) * MovementInternal::RAD_TO_DEG ) : camYaw;

					for ( const auto& fw : futureWalls )
					{
						if ( fw.gap <= 0.1f || fw.gap > 48.f )
							continue;
						const bool canHead = headAssist && fw.hasHead;
						const bool canLeg  = legAssist && fw.hasLeg;
						if ( !( canHead || canLeg ) )
							continue;

						const float dirYaw = std::atan2f( -fw.ny, -fw.nx ) * MovementInternal::RAD_TO_DEG;
						const float fovDeg = std::fabsf( WrapYaw( dirYaw - refYaw ) );
						if ( fovDeg > maxFov )
							continue;

						float tx = -fw.ny;
						float ty = fw.nx;
						if ( start.velocity.x * tx + start.velocity.y * ty < 0.f )
						{
							tx = -tx;
							ty = -ty;
						}

						const double closing = -static_cast< double >( start.velocity.x * fw.nx + start.velocity.y * fw.ny );
						const double needApp = static_cast< double >( std::max( fw.gap - k_safe_margin, 0.f ) ) / ( static_cast< double >( t ) * k_tick_dt ) - closing;
						float        steerYaw  = camYaw;
						float        steerSide = 0.f;
						if ( ApproachMove( mv, start, fw.nx, fw.ny, tx, ty, needApp, camYaw, steerYaw, steerSide ) )
						{
							const phys::CmdIn_t steerCmd = MakeMoveCmd( start, origBase, steerYaw, 0.f, steerSide, false, false, false, 0.f, tx, ty, fw.nx, fw.ny );
							ctx.abort                    = 0;
							phys::State_t   steerOut{ };
							phys::TickRec_t steerRec{ };
							if ( steerCmd.count >= 0 && phys::SimTick( &ctx, &mv, &start, &steerCmd, &steerOut, &steerRec ) && !ctx.abort && !( steerOut.flags & FL_ONGROUND ) )
							{
								best.valid     = true;
								best.isAssist  = true;
								best.kind      = canHead ? surf_head : surf_leg;
								best.yaw       = steerYaw;
								best.side      = steerSide;
								best.nx        = fw.nx;
								best.ny        = fw.ny;
								best.hitPos    = fw.hitPos;
								best.cmd       = steerCmd;
								best.predicted = steerOut;
								break;
							}
						}
					}
					if ( best.valid )
						break;
				}
			}
		}

		if ( !best.valid )
		{
			if ( SolacePort::Every( g_state.diagLogAt, 2000 ) )
				MESSAGE_INFO( "[wallsurf] no catch/wall (walls=%zu freeVz=%.1f freeZ=%.2f traces=%d ms=%.2f)",
				              walls.size( ), freeEnd.velocity.z, freeEnd.origin.z, traceHost.traces, elapsedMs( ) );
			g_state.active    = false;
			g_state.heldTicks = 0;
			g_state.idleTicks = std::min( g_state.idleTicks + 1, 1000 );
			if ( g_state.idleTicks > 4 )
				g_state.haveWall = false;
			return;
		}

		if ( !shared::publish( *pCommand, best.cmd ) )
			return;

		g_state.active     = true;
		g_state.kind       = best.kind;
		g_state.isAssist   = best.isAssist;
		g_state.command    = pCommand->CommandNumber;
		g_state.writtenCmd = best.cmd;
		g_state.haveWall   = true;
		g_state.lastWall   = { best.nx, best.ny, k_safe_margin, best.hitPos, best.kind == surf_leg, best.kind == surf_head };
		g_state.visOrigin  = best.predicted.origin;
		g_state.visNormal  = { best.nx, best.ny, 0.f };
		g_state.visVel     = best.predicted.velocity;
		g_state.drawUntil  = GetTickCount64( ) + 300;

		WallSurfActive   = true;
		WallSurfHeadMode = ( best.kind == surf_head );

		if ( !best.isAssist )
		{
			const bool freshHit = ( g_state.heldTicks == 0 && g_state.idleTicks >= 6 );
			++g_state.heldTicks;
			g_state.idleTicks = 0;

			if ( freshHit )
			{
				if ( best.kind == surf_head )
				{
					SolacePort::DetectionLine( detect_hs, "headsurfed" );
					Movement::PlayTrickSound( Movement::trick_sound_hs );
				}
				else
				{
					SolacePort::DetectionLine( detect_ls, "legsurfed" );
					Movement::PlayTrickSound( Movement::trick_sound_ls );
				}
			}
		}
		else
		{
			g_state.heldTicks = 0;
		}
	}

	bool WriteWallSurf( CUserCmd* pCommand )
	{
		if ( !WallSurfActive || !g_state.active || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd || g_state.command != pCommand->CommandNumber )
			return false;

		CBaseUserCmdPB* pBase      = pCommand->CSGOUserCmd.BaseUserCmd;
		const float     currentYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : g_state.writtenCmd.yaw;
		phys::CmdIn_t   adjusted   = g_state.writtenCmd;
		const float     yawShift   = WrapYaw( g_state.writtenCmd.yaw - currentYaw );
		if ( std::fabsf( yawShift ) > 1e-4f )
		{
			for ( int i = 0; i < adjusted.count; ++i )
			{
				if ( adjusted.e[ i ].hasYaw || i == 0 )
				{
					adjusted.e[ i ].hasYaw = 1;
					adjusted.e[ i ].dyaw   = WrapYaw( adjusted.e[ i ].dyaw + yawShift );
					break;
				}
			}
			adjusted.yaw = currentYaw;
		}

		if ( !shared::publish( *pCommand, adjusted ) )
			return false;

		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}

	void DrawWallSurf( )
	{
		if ( !g_state.active && GetTickCount64( ) >= g_state.drawUntil )
			return;

		const bool vis = WallSurfHeadMode ? Variables::Misc::HeadSurfVisualise : Variables::Misc::LegSurfVisualise;
		if ( !vis )
			return;

		const Colors color = g_state.isAssist ? Colors( 110, 195, 255, 220 )
			: ( g_state.kind == surf_head ? Colors( 255, 210, 60, 255 ) : Colors( 105, 235, 145, 255 ) );

		const Vector3D feet( g_state.visOrigin.x, g_state.visOrigin.y, g_state.visOrigin.z + 0.1f );
		const float    half         = 16.f;
		const Vector3D corners[ 4 ] = {
			Vector3D( feet.x - half, feet.y - half, feet.z ),
			Vector3D( feet.x + half, feet.y - half, feet.z ),
			Vector3D( feet.x + half, feet.y + half, feet.z ),
			Vector3D( feet.x - half, feet.y + half, feet.z ),
		};
		for ( int i = 0; i < 4; ++i )
			SolacePort::DrawWorldLine( corners[ i ], corners[ ( i + 1 ) & 3 ], color, 1.5f );

		const Vector3D p( g_state.lastWall.hitPos.x, g_state.lastWall.hitPos.y, g_state.lastWall.hitPos.z );
		const Vector3D n( g_state.visNormal.x, g_state.visNormal.y, 0.f );
		if ( n.x * n.x + n.y * n.y > 0.25f )
			SolacePort::DrawWorldLine( p, Vector3D( p.x + n.x * 12.f, p.y + n.y * 12.f, p.z ), color, 1.5f );
	}
}
