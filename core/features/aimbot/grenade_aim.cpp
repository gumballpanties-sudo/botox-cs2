#define NOMINMAX
#include "grenade_aim.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../renderer/drawing.h"
#include "../world/world_internal.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "grenade_math.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

using namespace n_grenade_math;

namespace
{
	constexpr float k_pi                  = 3.14159265358979323846f;
	constexpr float k_gravity_modifier    = 0.4f;
	constexpr float k_underhand_dampening = 0.3f;
	constexpr float k_underhand_lower     = 12.f;
	constexpr int k_path_max              = 400;
	constexpr float k_hull                = 2.f;
	constexpr int k_wall_rays             = 12;
	constexpr float k_wall_range          = 512.f;
	constexpr float k_bounce_slop         = 16.f;
	/* velocity-cs2 projectile.trajectory grenade mask minus player / npc / hitbox: cs2 grenades fly through pawns */
	constexpr std::uint64_t k_grenade_mask = CONTENTS_SOLID | CONTENTS_WINDOW | CONTENTS_PASS_BULLETS | CONTENTS_DEBRIS | CONTENTS_CSGO_GRENADE_CLIP;

	using path_t = std::array< Vector3D, k_path_max >;

	struct latch_t {
		std::uint32_t m_cmd = 0;
		std::uint16_t m_item = 0;
		bool m_pin          = false;
		bool m_window       = false;
		float m_strength    = 1.f;
		float m_speed       = 0.f;
	};

	constexpr std::uint32_t k_release_cmds = 8;

	latch_t g_latch{ };
	std::uint32_t g_release_cmd = 0;
	bool g_auto_released = false;
	bool g_has_solution  = false;
	bool g_logged        = false;
	int g_lock           = 0;
	path_t g_path{ };
	int g_path_count = 0;

	template< typename T >
	T read_field( const void* base, const char* cls, const char* field, const T fallback )
	{
		if ( !base )
			return fallback;
		const std::uint32_t off = SchemaManager::GetOffset( cls, field );
		return off ? *reinterpret_cast< const T* >( reinterpret_cast< std::uintptr_t >( base ) + off ) : fallback;
	}

	/* menu slot order = grenade labels in menu_tab_settings.cpp tab_aimbot */
	int grenade_slot( const std::uint16_t item )
	{
		switch ( item ) {
		case 43: return 0; // flashbang
		case 44: return 1; // he
		case 45: return 2; // smoke
		case 46:
		case 48: return 3; // molotov / incendiary
		case 47: return 4; // decoy
		default: return -1;
		}
	}

	float max_flight_time( const std::uint16_t item )
	{
		const int slot    = grenade_slot( item );
		const auto& types = GET_VARIABLE( g_variables.m_grenade_aim_types, std::vector< bool > );
		if ( slot < 0 || slot >= static_cast< int >( types.size( ) ) || !types[ slot ] )
			return 0.f;
		return slot <= 1 ? 1.5f : slot == 3 ? 2.f : 3.f;
	}

	/* CCSWeaponBaseVData m_flThrowVelocity; vdata = entity + m_nSubclassID + 8 ( f_chud weapon_vdata ) */
	float throw_velocity( void* weapon )
	{
		static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		if ( !weapon || !subclass )
			return 0.f;
		void* const vdata = *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 );
		if ( !vdata || IsBadReadPtr( vdata, 0x800 ) )
			return 0.f;
		return read_field< float >( vdata, "CCSWeaponBaseVData", "m_flThrowVelocity", 0.f );
	}

	/* the game's TraceShape returns "hit", false = clear path */
	bool seh_trace( CTraceFilter* filter, Vector3D from, Vector3D to, const float hull, CGameTrace* out )
	{
		CHullRay ray{ };
		if ( hull > 0.f ) {
			ray.Mins = Vector3D( -hull, -hull, -hull );
			ray.Maxs = Vector3D( hull, hull, hull );
			ray.Type = 2;
		}
		__try {
			return TraceManager::TraceShape( from, to, reinterpret_cast< CRay* >( &ray ), filter, out );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	struct trace_res_t {
		float m_fraction   = 1.f;
		bool m_start_solid = false;
		Vector3D m_end     = { };
		Vector3D m_normal  = { };
	};

	/* end = start + delta * fraction: CGameTrace End / Position disagree between line and hull users */
	trace_res_t trace( CTraceFilter* filter, const Vector3D& from, const Vector3D& to, const float hull )
	{
		CGameTrace raw{ };
		trace_res_t out{ };
		out.m_end = to;
		if ( !seh_trace( filter, from, to, hull, &raw ) || !std::isfinite( raw.Fraction ) || raw.Fraction >= 1.f )
			return out;

		out.m_fraction    = std::clamp( raw.Fraction, 0.f, 1.f );
		out.m_start_solid = raw.AllSolid;
		out.m_end         = from + ( to - from ) * out.m_fraction;
		out.m_normal      = raw.Normal;
		return out;
	}

	struct filters_t {
		CTraceFilter m_grenade;
		CTraceFilter m_world;
		filters_t( C_CSPlayerPawn* local )
			: m_grenade( local, k_grenade_mask, 3, 15 ), m_world( local, MASK_PLAYERSOLID_BRUSHONLY, 3, 15 )
		{
		}
	};

	/* ponytail: linear run / ballistic fall, floor under the start only; a strafing target over 1.5 s needs a movement sim */
	motion_t target_motion( filters_t& filters, C_CSPlayerPawn* pawn, const Vector3D& origin, const float lead, const float max_time, const float gravity )
	{
		CPlayerMovementServices* services = pawn->GetMovementServices( );
		const float duck                  = services ? std::clamp( services->GetDuckAmount( ), 0.f, 1.f ) : 0.f;
		const float height                = 36.f - 9.f * duck;

		motion_t out{ };
		out.m_center   = origin + Vector3D( 0.f, 0.f, height );
		out.m_velocity = pawn->GetAbsVelocity( );
		out.m_lead     = lead;
		out.m_gravity  = gravity;
		out.m_airborne = !( pawn->GetFlags( ) & 1 );

		if ( out.m_airborne ) {
			const trace_res_t tr = trace( &filters.m_world, out.m_center, out.m_center - Vector3D( 0.f, 0.f, 4096.f ), 0.f );
			out.m_floor_z        = tr.m_end.z + height;
		} else {
			out.m_velocity.z = 0.f;
			const float span = max_time + lead;
			out.m_wall_time  = span * trace( &filters.m_world, out.m_center, out.m_center + out.m_velocity * span, 0.f ).m_fraction;
		}
		return out;
	}

	/* ponytail: 12 flat rays from the target only, walls it can't see are missed; trace from the eye too if lobs over cover matter */
	int find_walls( filters_t& filters, const Vector3D& center, wall_t out[ k_wall_rays ] )
	{
		int count = 0;
		for ( int i = 0; i < k_wall_rays; ++i ) {
			const float yaw = 2.f * k_pi * static_cast< float >( i ) / k_wall_rays;
			const Vector3D dir( std::cos( yaw ), std::sin( yaw ), 0.f );

			const trace_res_t tr = trace( &filters.m_grenade, center, center + dir * k_wall_range, 0.f );
			if ( tr.m_fraction >= 1.f || tr.m_start_solid || std::fabs( tr.m_normal.z ) > 0.05f )
				continue;

			const Vector3D normal = Vector3D( tr.m_normal.x, tr.m_normal.y, 0.f ).Normalize( );
			if ( normal.IsZero( ) )
				continue;
			const float dist = dot( tr.m_end, normal ) + k_hull * ( std::fabs( normal.x ) + std::fabs( normal.y ) );

			const bool seen = std::any_of( out, out + count,
			                               [ & ]( const wall_t& wall ) { return dot( wall.m_normal, normal ) > 0.99f && std::fabs( wall.m_dist - dist ) < 4.f; } );
			if ( !seen )
				out[ count++ ] = { normal, dist };
		}
		return count;
	}

	/* tick sim; false = launch blocked or world before the target.
	   wall = exactly one bounce off that plane, then the last tick must land within k_bounce_slop of end */
	bool trace_path( filters_t& filters, const throw_t& th, const Vector3D& dir, const float time, const Vector3D& end, const wall_t* wall, path_t& path,
	                 int& count )
	{
		CTraceFilter* const filter = &filters.m_grenade;

		trace_res_t tr = trace( filter, th.m_eye, th.m_eye + dir * 22.f, k_hull );
		if ( tr.m_fraction < 1.f )
			return false;

		Vector3D position = tr.m_end - dir * 6.f;
		Vector3D velocity = dir * th.m_speed + th.m_inherit;

		count           = 0;
		path[ count++ ] = position;
		bool bounced    = false;

		/* bounce tick writes 2, end writes 1 */
		for ( float t = k_interval; t <= time && count < k_path_max - 3; t += k_interval ) {
			const float vz = velocity.z - th.m_gravity * k_interval;
			const Vector3D move( velocity.x * k_interval, velocity.y * k_interval, ( velocity.z + vz ) * 0.5f * k_interval );
			velocity.z = vz;

			tr = trace( filter, position, position + move, k_hull );

			if ( tr.m_fraction < 1.f ) {
				if ( !wall || bounced || tr.m_start_solid || dot( tr.m_normal, wall->m_normal ) < 0.99f )
					return false;

				bounced         = true;
				position        = tr.m_end;
				path[ count++ ] = position;
				velocity        = reflect( velocity, tr.m_normal ) * k_elasticity;

				tr = trace( filter, position, position + velocity * ( ( 1.f - tr.m_fraction ) * k_interval ), k_hull );
				if ( tr.m_fraction < 1.f )
					return false;
			}

			position        = tr.m_end;
			path[ count++ ] = position;
		}

		if ( wall && ( !bounced || ( position - end ).Length( ) > k_bounce_slop ) )
			return false;

		if ( trace( filter, position, end, k_hull ).m_fraction < 1.f )
			return false;

		path[ count++ ] = end;
		return true;
	}

	float normalize_yaw( const float y ) { return std::remainder( y, 360.f ); }

	float fov_to( const Vector3D& view, const Vector3D& aim )
	{
		Vector3D a{ }, b{ };
		n_world::angle_vectors( view, &a, nullptr, nullptr );
		n_world::angle_vectors( aim, &b, nullptr, nullptr );
		return std::acos( std::clamp( dot( a, b ), -1.f, 1.f ) ) * 180.f / k_pi;
	}

	void write_view( CUserCmd* cmd, const Vector3D& view )
	{
		if ( Vector3D* base = cmd->GetViewAngles( ) )
			*base = view;

		if ( !cmd->CSGOUserCmd.InputHistoryEntry.pRep )
			return;
		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			if ( auto* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ]; hist && hist->ViewAngles ) {
				hist->ViewAngles->Angle = view;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
		}
	}
}

void n_grenade_aim::reset( )
{
	g_latch         = { };
	g_release_cmd   = 0;
	g_auto_released = false;
	g_has_solution  = false;
	g_logged        = false;
	g_lock          = 0;
	g_path_count    = 0;
}

void n_grenade_aim::latch( CUserCmd* cmd )
{
	void* const weapon = Globals::ActiveWeapon;
	if ( !cmd || !weapon || !GET_VARIABLE( g_variables.m_grenade_aim, bool ) ) {
		g_latch = { };
		return;
	}

	const bool attack = cmd->IsHeld( IN_ATTACK ) || cmd->IsHeld( IN_SECOND_ATTACK );

	if ( cmd->CommandNumber != g_latch.m_cmd ) {
		latch_t next{ };
		next.m_cmd  = cmd->CommandNumber;
		next.m_item = reinterpret_cast< C_BaseEntity* >( weapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );

		if ( max_flight_time( next.m_item ) > 0.f ) {
			next.m_pin             = read_field< bool >( weapon, "C_BaseCSGrenade", "m_bPinPulled", false );
			const float throw_time = read_field< float >( weapon, "C_BaseCSGrenade", "m_fThrowTime", 0.f );
			float strength         = std::clamp( read_field< float >( weapon, "C_BaseCSGrenade", "m_flThrowStrength", 1.f ), 0.f, 1.f );
			/* velocity-cs2: the half strength jump / middle click snaps to 0.5 */
			if ( std::fabs( strength - 0.5f ) <= 0.1f )
				strength = 0.5f;
			next.m_strength = strength;
			next.m_speed    = throw_velocity( weapon );
			/* release cmd ( StartGrenadeThrow ) through the throw tick ( m_fThrowTime runs out ). csgo: m_fThrowTime is no pred field,
			   the client copy lags, so the window also stays open k_release_cmds after the release ( csgo mirrored release + 0.1 s ) */
			const bool release = next.m_pin && !attack;
			if ( release )
				g_release_cmd = next.m_cmd;
			const bool recent = g_release_cmd && next.m_cmd > g_release_cmd && next.m_cmd - g_release_cmd <= k_release_cmds;
			next.m_window     = throw_time > 0.f || release || recent;
			if ( next.m_window )
				MESSAGE_INFO( "[grenade aim] window cmd=%u pin=%d attack=%d throw_time=%.3f curtime=%.3f since_release=%u", next.m_cmd, next.m_pin,
				              attack, throw_time, GlobalVars::CurTime( ), g_release_cmd ? next.m_cmd - g_release_cmd : 0u );
		}
		g_latch = next;
	}

	if ( !g_latch.m_pin || !attack || !g_has_solution || !GET_VARIABLE( g_variables.m_grenade_aim_auto_throw, bool ) ||
	     !n_world::bind_active( GET_VARIABLE( g_variables.m_grenade_aim_key, key_bind_t ) ) )
		return;

	/* the solve needs the post-move eye, so release on the tick after a solution showed */
	for ( const std::uint64_t button : { static_cast< std::uint64_t >( IN_ATTACK ), static_cast< std::uint64_t >( IN_SECOND_ATTACK ) } ) {
		if ( !cmd->IsHeld( button ) )
			continue;
		cmd->SetButton( button, false );
		if ( !g_auto_released )
			cmd->AddSubtickButton( button, false, 0.f );
	}

	if ( !g_auto_released )
		MESSAGE_INFO( "[grenade aim] auto release ent=%d str=%.2f", g_lock, g_latch.m_strength );

	g_auto_released = true;
	g_latch.m_window = true;
}

void n_grenade_aim::aim( CUserCmd* cmd )
{
	g_path_count   = 0;
	g_has_solution = false;

	C_CSPlayerPawn* local = Globals::LocalPlayerPawn;
	const float max_time  = max_flight_time( g_latch.m_item );

	if ( !cmd || !local || !local->IsEntityAlive( ) || !GET_VARIABLE( g_variables.m_grenade_aim, bool ) || g_latch.m_cmd != cmd->CommandNumber ||
	     max_time <= 0.f || g_latch.m_speed <= 0.f ) {
		g_auto_released = false;
		g_logged        = false;
		return;
	}

	if ( !g_latch.m_pin && !g_latch.m_window ) {
		g_auto_released = false;
		g_logged        = false;
		return;
	}

	const bool key = n_world::bind_active( GET_VARIABLE( g_variables.m_grenade_aim_key, key_bind_t ) );
	if ( !key && !g_auto_released ) {
		g_lock = 0;
		return;
	}

	const float strength = g_latch.m_strength;
	CConVar* const sv_gravity = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( "sv_gravity" ) : nullptr;
	const float gravity       = sv_gravity && sv_gravity->value.fl > 0.f && sv_gravity->value.fl < 5000.f ? sv_gravity->value.fl : 800.f;

	CGameSceneNode* const own_node = local->GetSceneNode( );
	const bool post                = Prediction::Post.Valid && Prediction::PostCommand == cmd->CommandNumber;
	if ( !post && !own_node )
		return;
	const Vector3D origin  = post ? Prediction::Post.Origin : own_node->GetAbsOrigin( );
	const Vector3D own_vel = post ? Prediction::Post.Velocity : local->GetAbsVelocity( );

	throw_t th{ };
	th.m_eye = origin + local->GetViewOffset( );
	th.m_eye.z -= k_underhand_lower * ( 1.f - strength );
	th.m_inherit  = own_vel * 1.25f;
	th.m_speed    = std::clamp( g_latch.m_speed * 0.9f, 15.f, 750.f ) * ( k_underhand_dampening + ( 1.f - k_underhand_dampening ) * strength );
	th.m_gravity  = gravity * k_gravity_modifier;
	th.m_max_time = max_time;

	/* ponytail: scoreboard ping as the target lead, cs2 has no lerp / latency getter here yet */
	const int ping   = read_field< int >( Globals::LocalPlayerController, "CCSPlayerController", "m_iPing", 0 );
	const float lead = std::clamp( static_cast< float >( ping ), 0.f, 400.f ) * 0.001f;

	const float fov_limit = GET_VARIABLE( g_variables.m_grenade_aim_fov, float );
	const int arc         = GET_VARIABLE( g_variables.m_grenade_aim_arc, int );
	const bool bounce     = GET_VARIABLE( g_variables.m_grenade_aim_bounce, bool );

	Vector3D* camera       = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	Vector3D* base_view    = cmd->GetViewAngles( );
	const Vector3D current = camera ? *camera : base_view ? *base_view : Vector3D( );

	struct best_t {
		int m_index    = 0;
		float m_fov    = 1e9f;
		float m_time   = 0.f;
		int m_root     = 0;
		Vector3D m_view = { };
		bool m_bounce  = false;
	} best{ };

	filters_t filters( local );
	path_t scratch{ };
	const std::uint8_t local_team = local->GetTeamNum( );
	CCSPlayerController* local_ctrl = Globals::LocalPlayerController;

	for ( const auto& entry : Cache::GetEntitiesFromCache( ) ) {
		if ( !entry.pBaseEntity )
			continue;
		const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding( );
		if ( !binding || !binding->szName || std::strcmp( binding->szName, "CCSPlayerController" ) != 0 )
			continue;

		auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
		if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
			continue;

		auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
		if ( !pawn || pawn == local || pawn->GetHealth( ) <= 0 || pawn->GetTeamNum( ) == local_team )
			continue;
		CGameSceneNode* node = pawn->GetSceneNode( );
		if ( !node || read_field< bool >( node, "CGameSceneNode", "m_bDormant", false ) ||
		     read_field< bool >( pawn, "C_CSPlayerPawn", "m_bGunGameImmunity", false ) )
			continue;

		const int index       = EntitySystem::GetEntityIndex( entry.pBaseEntity );
		const motion_t motion = target_motion( filters, pawn, node->GetAbsOrigin( ), lead, max_time, gravity );

		/* lock skips the fov gate: a non-silent lob turns the camera far off the target */
		const float fov = fov_to( current, Math::CalculateAngle( th.m_eye, motion.m_center ) );
		if ( ( fov > fov_limit && index != g_lock ) || fov >= best.m_fov )
			continue;

		const auto take = [ & ]( Vector3D dir, const float time, const int root, const wall_t* wall ) {
			if ( ( arc == 1 && root != 0 ) || ( arc == 2 && root != 1 ) || dir.Length( ) < 1.f )
				return false;

			dir = dir.Normalize( );
			const Vector3D thrown = Math::CalculateAngle( Vector3D( ), dir );

			float pitch = 0.f;
			if ( !view_pitch( thrown.x, pitch ) )
				return false;

			int count = 0;
			if ( !trace_path( filters, th, dir, time, motion.at( time ), wall, scratch, count ) )
				return false;

			best         = { index, fov, time, root, Vector3D( pitch, thrown.y, 0.f ), wall != nullptr };
			g_path       = scratch;
			g_path_count = count;
			return true;
		};

		float times[ 2 ] = { };
		const int roots  = flight_times( th, motion, times );

		bool done = false;
		for ( int root = 0; root < roots && !done; ++root )
			done = take( launch_delta( th, motion.at( times[ root ] ), times[ root ] ), times[ root ], root, nullptr );
		if ( done || !bounce )
			continue;

		wall_t walls[ k_wall_rays ] = { };
		const int wall_count        = find_walls( filters, motion.m_center, walls );

		for ( int i = 0; i < wall_count && !done; ++i ) {
			const int wall_roots = bounce_times( th, walls[ i ], motion, times );
			for ( int root = 0; root < wall_roots && !done; ++root ) {
				Vector3D velocity{ };
				float hit_time = 0.f;
				if ( !bounce_launch( th, walls[ i ], motion.at( times[ root ] ), times[ root ], velocity, hit_time ) || hit_time < k_interval ||
				     times[ root ] - hit_time < k_interval )
					continue;
				done = take( velocity - th.m_inherit, times[ root ], root, &walls[ i ] );
			}
		}
	}

	g_lock = best.m_index;

	if ( !best.m_index ) {
		g_path_count = 0;
		if ( g_latch.m_window && !g_logged ) {
			g_logged = true;
			MESSAGE_INFO( "[grenade aim] throw window, no solution item=%d str=%.2f", g_latch.m_item, strength );
		}
		return;
	}

	Vector3D view( std::clamp( best.m_view.x, -89.f, 89.f ), normalize_yaw( best.m_view.y ), 0.f );
	if ( !std::isfinite( view.x ) || !std::isfinite( view.y ) ) {
		g_path_count = 0;
		return;
	}

	g_has_solution = true;

	if ( !GET_VARIABLE( g_variables.m_grenade_aim_silent, bool ) && Interfaces::pCSGOInput )
		Interfaces::pCSGOInput->SetViewAngles( view );

	if ( !g_latch.m_window )
		return;

	/* ponytail: no movement fix, the window is a few ticks; rotate the subtick move steps if throws drift the strafe */
	write_view( cmd, view );

	if ( !g_logged ) {
		g_logged = true;
		MESSAGE_INFO( "[grenade aim] throw ent=%d t=%.2f arc=%d bnc=%d view=%.2f/%.2f str=%.2f lead=%.0fms post=%d", best.m_index, best.m_time,
		              best.m_root, best.m_bounce, view.x, view.y, strength, lead * 1000.f, post );
	}
}

void n_grenade_aim::paint( )
{
	if ( !GET_VARIABLE( g_variables.m_grenade_aim_draw, bool ) || g_path_count < 2 || !Globals::LocalPlayerPawn ||
	     !Globals::LocalPlayerPawn->IsEntityAlive( ) )
		return;

	const c_color& c = GET_VARIABLE( g_variables.m_grenade_aim_color, c_color );
	const Colors color( c[ 0 ], c[ 1 ], c[ 2 ], c[ 3 ] );

	Vector2D previous{ };
	bool has_previous = false;
	for ( int i = 0; i < g_path_count; ++i ) {
		Vector2D screen{ };
		if ( !Math::WorldToScreen( g_path[ i ], screen ) ) {
			has_previous = false;
			continue;
		}
		if ( has_previous )
			RenderStackSystem::Line::Draw( previous, screen, color, 1.5f );
		previous     = screen;
		has_previous = true;
	}

	Vector2D end{ };
	if ( Math::WorldToScreen( g_path[ g_path_count - 1 ], end ) )
		RenderStackSystem::Circle::Fill( end, 4.f, color );
}
