#define NOMINMAX
#include "aimbot.h"
#include "grenade_aim.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../esp/esp.h"
#include "../prediction/prediction.h"
#include "../../../ext/imgui/imgui.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/bone_system.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"
#include "../../../valve/structs/c_user_cmd.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

namespace
{
	constexpr float k_pi  = 3.14159265358979323846f;
	constexpr float k_rad = k_pi / 180.f;
	constexpr float k_deg = 180.f / k_pi;

	bool key_active( const key_bind_t& bind )
	{
		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		const bool focused = process == GetCurrentProcessId( );
		const bool blocked = g_menu.m_opened || !focused;
		const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

		switch ( bind.m_key_style ) {
		case 0: return !g_menu.m_opened;
		case 1: return down( bind.m_key ) && !blocked;
		case 2: {
			static bool was_down = false;
			static bool on       = false;
			const bool is_down   = down( bind.m_key );
			if ( was_down && !is_down && !blocked )
				on = !on;
			was_down = is_down;
			return on && !g_menu.m_opened;
		}
		default: return false;
		}
	}

	template< typename T >
	T read_schema( const void* base, const char* cls, const char* field, const T fallback = T{ } )
	{
		if ( !base )
			return fallback;
		const std::uint32_t off = SchemaManager::GetOffset( cls, field );
		if ( !off )
			return fallback;
		return *reinterpret_cast< const T* >( reinterpret_cast< std::uintptr_t >( base ) + off );
	}

	float normalize_yaw( float y )
	{
		while ( y > 180.f )
			y -= 360.f;
		while ( y < -180.f )
			y += 360.f;
		return y;
	}

	Vector3D normalize_angles( Vector3D a )
	{
		a.x = std::clamp( a.x, -89.f, 89.f );
		a.y = normalize_yaw( a.y );
		a.z = 0.f;
		return a;
	}

	float angle_fov( const Vector3D& view, const Vector3D& target )
	{
		const float dp = std::clamp( view.x - target.x, -89.f, 89.f );
		const float dy = normalize_yaw( view.y - target.y );
		return std::sqrt( dp * dp + dy * dy );
	}

	void angle_vectors( const Vector3D& ang, Vector3D& fwd )
	{
		const float sp = std::sin( ang.x * k_rad ), cp = std::cos( ang.x * k_rad );
		const float sy = std::sin( ang.y * k_rad ), cy = std::cos( ang.y * k_rad );
		fwd = Vector3D( cp * cy, cp * sy, -sp );
	}

	bool safe_bone_pos( C_CSPlayerPawn* pawn, const int bone_idx, Vector3D& out )
	{
		if ( !pawn )
			return false;
		__try {
			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node )
				return false;
			CBoneData* bones = node->GetModelState( ).GetBoneData;
			if ( !bones )
				return false;
			out = bones[ bone_idx ].position;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool is_visible( C_CSPlayerPawn* local_pawn, C_CSPlayerPawn* target_pawn, const Vector3D& from, const Vector3D& to )
	{
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( !TraceManager::TraceShape( from, to, &ray, &filter, &trace ) )
				return true;
			return trace.Fraction > 0.97f || trace.Entity == target_pawn;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool is_sniper( const std::uint16_t def_idx )
	{
		return def_idx == 9 || def_idx == 11 || def_idx == 38 || def_idx == 40; // awp, g3sg1, scar20, ssg08
	}

	bool is_non_gun( const std::uint16_t def_idx )
	{
		return def_idx == 0 || ( def_idx >= 41 && def_idx <= 49 ) || def_idx == 57 || def_idx == 59 || def_idx >= 500;
	}

	// botox csgo weapon_group, order = m_aimbot_class_*: pistol, heavy pistol, rifle, smg, sniper, scout, heavy; -1 = general
	int weapon_class( const std::uint16_t def_idx )
	{
		switch ( def_idx ) {
		case 4: case 2: case 36: case 30: case 63: case 61: case 32: case 3: return 0;   // glock elite p250 tec9 cz75 usp p2000 fiveseven
		case 1: case 64: return 1;                                                         // deagle revolver
		case 7: case 8: case 10: case 13: case 16: case 60: case 39: return 2;             // ak aug famas galil m4a4 m4a1s sg553
		case 17: case 33: case 24: case 19: case 26: case 34: case 23: return 3;           // mac10 mp7 ump p90 bizon mp9 mp5sd
		case 9: case 11: case 38: return 4;                                                // awp g3sg1 scar20
		case 40: return 5;                                                                 // ssg08
		case 35: case 25: case 29: case 14: case 28: case 27: return 6;                    // nova xm sawedoff m249 negev mag7
		default: return -1;
		}
	}

	struct aim_settings_t {
		float fov, smooth, rcs_scale;
		std::uint32_t hitboxes; // bit per slot: head, neck, chest, stomach
	};

	std::uint32_t hitbox_mask( const std::vector< bool >& v, const std::size_t base )
	{
		std::uint32_t m = 0;
		for ( std::size_t s = 0; s < 4 && base + s < v.size( ); ++s )
			if ( v[ base + s ] )
				m |= 1u << s;
		return m;
	}

	aim_settings_t weapon_settings( const std::uint16_t def_idx )
	{
		const int c = weapon_class( def_idx );
		if ( c >= 0 && GET_VARIABLE( g_variables.m_aimbot_class_override, std::vector< bool > )[ c ] )
			return { GET_VARIABLE( g_variables.m_aimbot_class_fov, std::vector< float > )[ c ],
			         GET_VARIABLE( g_variables.m_aimbot_class_smooth, std::vector< float > )[ c ],
			         GET_VARIABLE( g_variables.m_aimbot_class_rcs_scale, std::vector< float > )[ c ],
			         hitbox_mask( GET_VARIABLE( g_variables.m_aimbot_class_hitboxes, std::vector< bool > ), static_cast< std::size_t >( c ) * 7 ) };
		return { GET_VARIABLE( g_variables.m_aimbot_fov, float ), GET_VARIABLE( g_variables.m_aimbot_smooth, float ),
		         GET_VARIABLE( g_variables.m_aimbot_rcs, bool ) ? GET_VARIABLE( g_variables.m_aimbot_rcs_scale, float ) : 0.f,
		         hitbox_mask( GET_VARIABLE( g_variables.m_aimbot_hitboxes, std::vector< bool > ), 0 ) };
	}

	std::atomic< float > g_draw_fov{ 0.f }; // createmove -> render thread

	Vector3D get_aim_punch( C_CSPlayerPawn* pawn )
	{
		if ( !pawn )
			return { };

		if ( void* svc = read_schema< void* >( pawn, "C_CSPlayerPawn", "m_pAimPunchServices" ) ) {
			const Vector3D pred   = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" );
			const Vector3D unpred = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" );
			return pred + unpred;
		}
		return read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_aimPunchAngle" );
	}

	bool seh_read_spread( void* weapon, float( __fastcall* fn_spread )( void* ), float( __fastcall* fn_inacc )( void*, float*, float* ),
	                      float& out_spread, float& out_inacc )
	{
		__try {
			out_spread = fn_spread( weapon );
			float dx = 0.f, dy = 0.f;
			out_inacc = fn_inacc( weapon, &dx, &dy );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	// CS2 spread compensation using client.dll GetSpread/GetInaccuracy + tier0 RandomSeed/RandomFloat
	Vector3D apply_nospread( C_CSWeapon* weapon, const int seed, const Vector3D& aim_angle )
	{
		if ( !weapon )
			return aim_angle;

		using fn_spread_t     = float( __fastcall* )( void* );
		using fn_inaccuracy_t = float( __fastcall* )( void*, float*, float* );
		static auto fn_spread = reinterpret_cast< fn_spread_t >(
			Utils::Memory::SignatureScan( "client.dll", "48 63 91 00 1A 00 00 48 8B 81 88 03 00 00 85 D2 78 10 48 83 FA 02 73 0A F3 0F 10 84 90 50 07 00" ) );
		static auto fn_inaccuracy = reinterpret_cast< fn_inaccuracy_t >(
			Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 10 55 56 57 48 81 EC B0 00 00 00 44" ) );

		using fn_rand_seed_t  = void( __fastcall* )( int );
		using fn_rand_float_t = float( __fastcall* )( float, float );
		static const HMODULE tier0     = GetModuleHandleA( "tier0.dll" );
		static auto fn_rand_seed       = tier0 ? reinterpret_cast< fn_rand_seed_t >( GetProcAddress( tier0, "RandomSeed" ) ) : nullptr;
		static auto fn_rand_float      = tier0 ? reinterpret_cast< fn_rand_float_t >( GetProcAddress( tier0, "RandomFloat" ) ) : nullptr;

		if ( !fn_spread || !fn_inaccuracy || !fn_rand_seed || !fn_rand_float )
			return aim_angle;

		float spread     = 0.f;
		float inaccuracy = 0.f;
		if ( !seh_read_spread( weapon, fn_spread, fn_inaccuracy, spread, inaccuracy ) )
			return aim_angle;

		const float total = spread + inaccuracy;
		if ( total <= 1e-5f || total > 0.5f )
			return aim_angle;

		fn_rand_seed( seed + 1 );
		const float r1 = fn_rand_float( 0.f, 1.f );
		const float r2 = fn_rand_float( 0.f, 2.f * k_pi );
		const float r3 = fn_rand_float( 0.f, 1.f );
		const float r4 = fn_rand_float( 0.f, 2.f * k_pi );

		const float sx = std::cos( r2 ) * ( r1 * inaccuracy ) + std::cos( r4 ) * ( r3 * spread );
		const float sy = std::sin( r2 ) * ( r1 * inaccuracy ) + std::sin( r4 ) * ( r3 * spread );

		Vector3D fwd{ }, right{ }, up{ };
		const float sp = std::sin( aim_angle.x * k_rad ), cp = std::cos( aim_angle.x * k_rad );
		const float sy_a = std::sin( aim_angle.y * k_rad ), cy_a = std::cos( aim_angle.y * k_rad );
		fwd   = Vector3D( cp * cy_a, cp * sy_a, -sp );
		right = Vector3D( -sy_a, cy_a, 0.f );
		up    = Vector3D( sp * cy_a, sp * sy_a, cp );

		const Vector3D dir = fwd + right * sx + up * sy;
		Vector3D out       = aim_angle;
		out.x              = -std::atan2( dir.z, std::sqrt( dir.x * dir.x + dir.y * dir.y ) ) * k_deg;
		out.y              = std::atan2( dir.y, dir.x ) * k_deg;
		return normalize_angles( out );
	}

	std::chrono::steady_clock::time_point g_trigger_first_hit{ };
	bool g_trigger_holding = false;

	void run_triggerbot( C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, CUserCmd* cmd )
	{
		if ( !GET_VARIABLE( g_variables.m_triggerbot_enable, bool ) || !key_active( GET_VARIABLE( g_variables.m_triggerbot_key, key_bind_t ) ) ) {
			g_trigger_holding = false;
			return;
		}

		Vector3D* view = cmd->GetViewAngles( );
		if ( !view )
			return;

		const Vector3D punch = get_aim_punch( local_pawn );
		Vector3D fwd{ };
		angle_vectors( normalize_angles( *view + punch * 2.f ), fwd );

		const Vector3D start = Prediction::ShootPosition( cmd );
		const Vector3D end   = start + fwd * 8192.f;

		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		bool hit = false;
		__try {
			hit = TraceManager::TraceShape( start, end, &ray, &filter, &trace ) && trace.Entity && trace.Entity->IsEntityPlayer( );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			hit = false;
		}

		if ( !hit ) {
			g_trigger_holding = false;
			return;
		}

		auto* target = reinterpret_cast< C_CSPlayerPawn* >( trace.Entity );
		if ( target == local_pawn || target->GetHealth( ) <= 0 ) {
			g_trigger_holding = false;
			return;
		}
		if ( !GET_VARIABLE( g_variables.m_triggerbot_teammates, bool ) && target->GetTeamNum( ) == local_pawn->GetTeamNum( ) ) {
			g_trigger_holding = false;
			return;
		}

		const auto now = std::chrono::steady_clock::now( );
		if ( !g_trigger_holding ) {
			g_trigger_first_hit = now;
			g_trigger_holding   = true;
		}

		const int delay_ms = GET_VARIABLE( g_variables.m_triggerbot_delay_ms, int );
		if ( delay_ms > 0 && std::chrono::duration_cast< std::chrono::milliseconds >( now - g_trigger_first_hit ).count( ) < delay_ms )
			return;

		if ( Globals::ActiveWeapon ) {
			const int next_tick = Globals::ActiveWeapon->GetNextPrimaryAttackTick( );
			if ( next_tick > static_cast< int >( local_ctrl->GetTickBase( ) ) )
				return;
		}

		cmd->SetButton( IN_ATTACK, true );
		cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}
}

void f_aimbot::setup( ) { }
void f_aimbot::shutdown( ) { }
void f_aimbot::on_frame_stage( int ) { }
void f_aimbot::on_override_view( CViewSetup* ) { }
void f_aimbot::on_paint( ) { n_grenade_aim::paint( ); }

void f_aimbot::on_render( ImDrawList* list )
{
	if ( !list || g_ctx.m_unloading || !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) || !GET_VARIABLE( g_variables.m_aimbot_draw_fov, bool ) )
		return;
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return;

	const float fov = g_draw_fov.load( );
	if ( fov <= 0.f || fov >= 90.f )
		return;

	const float sw     = static_cast< float >( g_ctx.m_width );
	const float sh     = static_cast< float >( g_ctx.m_height );
	const float radius = std::tan( fov * 0.5f * k_rad ) / std::tan( 45.f * k_rad ) * ( sh * 0.5f );
	list->AddCircle( ImVec2( sw * 0.5f, sh * 0.5f ), radius, GET_VARIABLE( g_variables.m_aimbot_fov_color, c_color ).get_u32( ), 64, 1.f );
}

void f_aimbot::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd || !cmd->Base( ) )
		return;

	C_CSPlayerPawn* local_pawn      = Globals::LocalPlayerPawn;
	CCSPlayerController* local_ctrl = Globals::LocalPlayerController;
	if ( !local_pawn || !local_ctrl || !local_pawn->IsEntityAlive( ) )
		return;

	n_grenade_aim::latch( cmd );
	run_triggerbot( local_pawn, local_ctrl, cmd );

	if ( !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) )
		return;

	std::uint16_t weapon_def = 0;
	if ( Globals::ActiveWeapon )
		weapon_def = reinterpret_cast< C_BaseEntity* >( Globals::ActiveWeapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
	const aim_settings_t settings = weapon_settings( weapon_def );
	g_draw_fov.store( Globals::ActiveWeapon && is_non_gun( weapon_def ) ? 0.f : settings.fov );

	if ( !key_active( GET_VARIABLE( g_variables.m_aimbot_key, key_bind_t ) ) )
		return;
	if ( Globals::ActiveWeapon && is_non_gun( weapon_def ) )
		return;

	Vector3D* base_view = cmd->GetViewAngles( );
	Vector3D* cam_view  = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	Vector3D* active_view = ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && cam_view ) ? cam_view : base_view;
	if ( !active_view )
		return;

	const Vector3D local_eye = Prediction::ShootPosition( cmd );
	const Vector3D punch     = get_aim_punch( local_pawn );
	const float rcs_scale    = settings.rcs_scale;
	const Vector3D cur_aim   = normalize_angles( *active_view + punch * rcs_scale );

	const float max_fov      = settings.fov;
	const bool teammates     = GET_VARIABLE( g_variables.m_aimbot_teammates, bool );
	const bool vis_check     = GET_VARIABLE( g_variables.m_aimbot_vis_check, bool );
	const bool autowall      = GET_VARIABLE( g_variables.m_aimbot_autowall, bool );
	const int min_damage     = GET_VARIABLE( g_variables.m_aimbot_min_damage, int );
	const std::uint32_t hitbox_mask = settings.hitboxes;
	const uint8_t local_team = local_pawn->GetTeamNum( );

	// fixed indices shift on agent models with a different skeleton: by-name hitbox centre first, index only as fallback
	static constexpr int k_bones[]              = { BONE_HEAD_0, BONE_NECK_0, BONE_SPINE_3, BONE_SPINE_1 };
	static constexpr const char* k_bone_names[] = { "head_0", "neck_0", "spine_3", "spine_1" };
	static constexpr int k_hitgroups[]          = { 1, 8, 2, 3 }; // head, neck, chest, stomach

	float best_fov      = max_fov;
	Vector3D best_angle = { };
	bool found          = false;

	const auto entities = Cache::GetEntitiesFromCache( );
	for ( const auto& entry : entities ) {
		if ( !entry.pBaseEntity )
			continue;
		const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding( );
		if ( !binding || !binding->szName || std::strcmp( binding->szName, "CCSPlayerController" ) != 0 )
			continue;

		auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
		if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
			continue;

		auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
		if ( !pawn || pawn == local_pawn || pawn->GetHealth( ) <= 0 )
			continue;
		if ( read_schema< bool >( pawn->GetSceneNode( ), "CGameSceneNode", "m_bDormant", false ) )
			continue;
		if ( !teammates && pawn->GetTeamNum( ) == local_team )
			continue;

		Vector3D centers[ 4 ]{ };
		const std::uint32_t have = n_esp::hitbox_centers( pawn, k_bone_names, 4, centers );

		auto try_bone = [ & ]( const int slot ) {
			Vector3D pos{ };
			if ( have & ( 1u << slot ) )
				pos = centers[ slot ];
			else if ( !safe_bone_pos( pawn, k_bones[ slot ], pos ) )
				return;
			// botox csgo passes_gate: seen, else autowall + min damage through the wall ( autowall alone also gates )
			if ( ( vis_check || autowall ) && !is_visible( local_pawn, pawn, local_eye, pos ) ) {
				if ( !autowall )
					return;
				const float dmg = n_esp::wall_damage( local_pawn, local_eye, pos, ctrl->GetPawnHandle( ).GetEntryIndex( ), k_hitgroups[ slot ] );
				if ( dmg <= 0.f || dmg < static_cast< float >( min_damage ) )
					return;
			}
			const Vector3D ang = normalize_angles( Math::CalculateAngle( local_eye, pos ) );
			const float fov    = angle_fov( cur_aim, ang );
			if ( fov < best_fov ) {
				best_fov   = fov;
				best_angle = ang;
				found      = true;
			}
		};

		for ( int s = 0; s < 4; ++s )
			if ( hitbox_mask & ( 1u << s ) )
				try_bone( s );
	}

	static Vector3D s_old_punch{ };
	if ( !found ) {
		if ( rcs_scale > 0.f && cmd->IsHeld( IN_ATTACK ) && local_pawn->GetShotsFired( ) > 1 ) {
			const Vector3D delta = ( punch - s_old_punch ) * rcs_scale;
			Vector3D rcs_ang     = normalize_angles( *active_view - delta );
			if ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( rcs_ang );
			if ( base_view )
				*base_view = rcs_ang;
		}
		s_old_punch = punch;
		return;
	}
	s_old_punch = punch;

	if ( GET_VARIABLE( g_variables.m_aimbot_autoscope, bool ) && is_sniper( weapon_def ) &&
	     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
		cmd->SetButton( IN_SECOND_ATTACK, true );
		return;
	}

	Vector3D target = normalize_angles( best_angle - punch * rcs_scale );
	if ( GET_VARIABLE( g_variables.m_aimbot_nospread, bool ) )
		target = apply_nospread( Globals::ActiveWeapon, cmd->Base( )->RandomSeed, target );

	const bool silent  = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	const float smooth = silent ? 1.f : ( std::max )( settings.smooth, 1.f );
	Vector3D final_ang = *active_view;
	if ( smooth > 1.f ) {
		const float dp = target.x - active_view->x;
		const float dy = normalize_yaw( target.y - active_view->y );
		final_ang.x += dp / smooth;
		final_ang.y += dy / smooth;
		final_ang = normalize_angles( final_ang );
	} else {
		final_ang = target;
	}

	if ( !silent && Interfaces::pCSGOInput )
		Interfaces::pCSGOInput->SetViewAngles( final_ang );

	if ( base_view )
		*base_view = final_ang;

	if ( cmd->CSGOUserCmd.InputHistoryEntry.pRep ) {
		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			if ( auto* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ]; hist && hist->ViewAngles ) {
				hist->ViewAngles->Angle = final_ang;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
		}
	}

	if ( GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) && Globals::ActiveWeapon ) {
		if ( Globals::ActiveWeapon->GetClip( ) > 0 &&
		     Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) ) ) {
			cmd->SetButton( IN_ATTACK, true );
			cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
		}
	}
}

void f_aimbot::on_event( void*, const char* ) { }
void f_aimbot::on_level_init( const char* )
{
	g_trigger_holding = false;
	n_grenade_aim::reset( );
}
void f_aimbot::on_level_shutdown( )
{
	g_trigger_holding = false;
	n_grenade_aim::reset( );
}
