#define NOMINMAX
#include "aimbot.h"
#include "grenade_aim.h"
#include "hit_chance.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../cmd_buttons.h"
#include "../esp/esp.h"
#include "../hud/hud.h"
#include "../prediction/prediction.h"
#include "../prediction/run_command_trial.h"
#include "../../../ext/imgui/imgui.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/bone_system.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/hitbox_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"
#include "../../../valve/structs/c_csgo_input.h"
#include "../../../valve/structs/c_user_cmd.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace
{
	constexpr float k_pi             = 3.14159265358979323846f;
	constexpr float k_two_pi         = 6.28318530717958647692f;
	constexpr float k_rad            = k_pi / 180.f;
	constexpr float k_deg            = 180.f / k_pi;
	constexpr int k_max_players      = 64;
	constexpr int k_backtrack_ticks  = 32;
	constexpr int k_max_bones        = 64;
	constexpr int k_hitchance_seeds  = 256;
	constexpr float k_ray_dist       = 8192.f;

	// Hitbox group mapping matching our 6-item UI multi-combo
	enum e_aim_group : int {
		aim_group_head    = 0,
		aim_group_neck    = 1,
		aim_group_chest   = 2,
		aim_group_stomach = 3,
		aim_group_arms    = 4,
		aim_group_legs    = 5,
		aim_group_count   = 6
	};

	struct EngineBindings {
		using GetInaccuracyFn      = float( __fastcall* )( void*, float*, float* );
		using GetSpreadFn          = float( __fastcall* )( void* );
		using ComputeRandomSeedFn  = std::uint32_t( __fastcall* )( C_CSPlayerPawn*, const Vector3D*, int );
		using CalculateSpreadFn    = void( __fastcall* )( std::uint16_t, int, int, int, float, float, float, float*, float* );
		using GetHitboxSetFn       = CHitboxSet*( __fastcall* )( C_CSPlayerPawn*, int );
		using CalcWorldBonesFn     = void( __fastcall* )( CSkeletonInstance*, std::uint32_t );
		using LookupBoneFn         = int( __fastcall* )( C_CSPlayerPawn*, const char* );
		using GetWeaponVDataFn     = void*( __fastcall* )( void* );
		using RandomSeedFn         = void( __fastcall* )( int );
		using RandomFloatFn        = float( __fastcall* )( float, float );

		GetInaccuracyFn     get_inaccuracy   = nullptr;
		GetSpreadFn         get_spread       = nullptr;
		ComputeRandomSeedFn compute_seed     = nullptr;
		CalculateSpreadFn   calc_spread      = nullptr;
		GetHitboxSetFn      get_hitbox_set   = nullptr;
		CalcWorldBonesFn    calc_world_bones = nullptr;
		LookupBoneFn        lookup_bone      = nullptr;
		GetWeaponVDataFn    get_weapon_vdata = nullptr;
		RandomSeedFn        random_seed      = nullptr;
		RandomFloatFn       random_float     = nullptr;
		bool                resolved         = false;

		void resolve( )
		{
			if ( resolved )
				return;
			resolved = true;

			get_inaccuracy = reinterpret_cast< GetInaccuracyFn >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 10 55 56 57 48 81 EC B0 00 00 00 44" ) );
			get_spread = reinterpret_cast< GetSpreadFn >(
				Utils::Memory::SignatureScan( "client.dll", "40 57 41 56 48 83 EC 78 48 8B F9 E8 ? ? ? ? 4C 8B F0" ) );
			if ( auto* seed_body = Utils::Memory::SignatureScan(
					 "client.dll", "57 48 81 EC F0 00 00 00 F3 0F 10 0A 48 8D 8C 24 10 01 00 00" ) ) {
				compute_seed = reinterpret_cast< ComputeRandomSeedFn >( seed_body - 5 );
			}
			calc_spread = reinterpret_cast< CalculateSpreadFn >(
				Utils::Memory::SignatureScan( "client.dll", "48 8B C4 48 89 58 18 48 89 68 20 89 50 10 56 57 41 54 41 56 41 57 48 81 EC E0 00 00 00" ) );
			get_hitbox_set = reinterpret_cast< GetHitboxSetFn >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 08 48 89 74 24 10 57 48 81 EC 40 01 00 00 8B DA" ) );
			calc_world_bones = reinterpret_cast< CalcWorldBonesFn >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 B8 98 42 00 00" ) );
			lookup_bone = reinterpret_cast< LookupBoneFn >(
				Utils::Memory::SignatureScan( "client.dll", "40 53 48 83 EC 20 48 8B 89 30 03 00 00 48 8B DA" ) );
			get_weapon_vdata = reinterpret_cast< GetWeaponVDataFn >(
				Utils::Memory::SignatureScan( "client.dll", "8B 91 ? ? ? ? 45 33 D2 83 FA FF 74 4D 48 8B 0D" ) );

			if ( const HMODULE tier0 = GetModuleHandleA( "tier0.dll" ) ) {
				random_seed  = reinterpret_cast< RandomSeedFn >( GetProcAddress( tier0, "RandomSeed" ) );
				random_float = reinterpret_cast< RandomFloatFn >( GetProcAddress( tier0, "RandomFloat" ) );
			}
		}
	};

	EngineBindings g_engine{ };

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

	bool key_active( const key_bind_t& bind )
	{
		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		const bool focused = process == GetCurrentProcessId( );
		const bool blocked = g_menu.m_opened || !focused;
		const auto down    = [ & ]( const int key ) {
			return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0;
		};

		static bool s_was_down[ 256 ] = { };
		static bool s_toggled[ 256 ]  = { };

		switch ( bind.m_key_style ) {
		case 0: return !g_menu.m_opened;
		case 1: return down( bind.m_key ) && !blocked;
		case 2: {
			if ( bind.m_key > 0 && bind.m_key < 256 ) {
				const bool is_down = down( bind.m_key );
				if ( s_was_down[ bind.m_key ] && !is_down && !blocked )
					s_toggled[ bind.m_key ] = !s_toggled[ bind.m_key ];
				s_was_down[ bind.m_key ] = is_down;
				return s_toggled[ bind.m_key ] && !g_menu.m_opened;
			}
			return false;
		}
		default: return false;
		}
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
		if ( !std::isfinite( a.x ) || !std::isfinite( a.y ) || !std::isfinite( a.z ) )
			return { };
		a.x = std::clamp( a.x, -89.f, 89.f );
		a.y = normalize_yaw( a.y );
		a.z = normalize_yaw( a.z );
		return a;
	}

	Vector3D clamp_pitch_yaw( Vector3D a )
	{
		a   = normalize_angles( a );
		a.z = 0.f;
		return a;
	}

	float angle_fov( const Vector3D& view, const Vector3D& target )
	{
		const float dp = std::clamp( view.x - target.x, -89.f, 89.f );
		const float dy = normalize_yaw( view.y - target.y );
		return std::sqrtf( dp * dp + dy * dy );
	}

	float dot_vec( const Vector3D& a, const Vector3D& b )
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	Vector3D cross_vec( const Vector3D& a, const Vector3D& b )
	{
		return {
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x
		};
	}

	void angle_vectors( const Vector3D& ang, Vector3D& fwd, Vector3D* right = nullptr, Vector3D* up = nullptr )
	{
		const float sp = std::sinf( ang.x * k_rad ), cp = std::cosf( ang.x * k_rad );
		const float sy = std::sinf( ang.y * k_rad ), cy = std::cosf( ang.y * k_rad );
		const float sr = std::sinf( ang.z * k_rad ), cr = std::cosf( ang.z * k_rad );

		fwd = { cp * cy, cp * sy, -sp };
		if ( right ) {
			*right = {
				-1.f * sr * sp * cy + -1.f * cr * -sy,
				-1.f * sr * sp * sy + -1.f * cr * cy,
				-1.f * sr * cp
			};
		}
		if ( up ) {
			*up = {
				cr * sp * cy + -sr * -sy,
				cr * sp * sy + -sr * cy,
				cr * cp
			};
		}
	}

	Vector3D vector_angles( const Vector3D& fwd )
	{
		const float hyp = std::sqrtf( fwd.x * fwd.x + fwd.y * fwd.y );
		Vector3D out{ };
		if ( hyp < 1e-6f ) {
			out.x = ( fwd.z > 0.f ) ? -89.f : 89.f;
			out.y = 0.f;
		} else {
			out.x = -std::atan2f( fwd.z, hyp ) * k_deg;
			out.y = std::atan2f( fwd.y, fwd.x ) * k_deg;
		}
		out.z = 0.f;
		return out;
	}

	Vector3D rotate_by_quat( const Vector3D& v, const float* q )
	{
		// Quaternion layout in bone matrix: x, y, z, w
		const Vector3D u{ q[ 0 ], q[ 1 ], q[ 2 ] };
		const float s = q[ 3 ];
		const Vector3D uv  = cross_vec( u, v );
		const Vector3D uuv = cross_vec( u, uv );
		return v + ( uv * s + uuv ) * 2.f;
	}

	// Shortest distance squared from infinite ray (origin + t * dir, t >= 0) to segment [a, b]
	float ray_segment_distance_sq( const Vector3D& ray_origin, const Vector3D& ray_dir, const Vector3D& seg_a, const Vector3D& seg_b )
	{
		const Vector3D u = seg_b - seg_a;
		const Vector3D w = seg_a - ray_origin;
		const float uu   = dot_vec( u, u );
		const float uv   = dot_vec( u, ray_dir );
		const float vv   = dot_vec( ray_dir, ray_dir );
		const float uw   = dot_vec( u, w );
		const float vw   = dot_vec( ray_dir, w );

		float s = 0.f;
		float t = 0.f;
		const float denom = uu * vv - uv * uv;
		if ( denom > 1e-6f ) {
			s = std::clamp( ( uv * vw - vv * uw ) / denom, 0.f, 1.f );
			t = std::max( ( uv * s + vw ) / vv, 0.f );
		} else {
			s = 0.f;
			t = std::max( vw / std::max( vv, 1e-6f ), 0.f );
		}
		const Vector3D closest_seg = seg_a + u * s;
		const Vector3D closest_ray = ray_origin + ray_dir * t;
		const Vector3D diff        = closest_seg - closest_ray;
		return dot_vec( diff, diff );
	}

	bool is_sniper( const std::uint16_t def_idx )
	{
		return def_idx == 9 || def_idx == 11 || def_idx == 38 || def_idx == 40;
	}

	bool is_revolver( const std::uint16_t def_idx )
	{
		return def_idx == 64;
	}

	bool is_shotgun( const std::uint16_t def_idx )
	{
		return def_idx == 25 || def_idx == 27 || def_idx == 29 || def_idx == 35;
	}

	bool is_non_gun( const std::uint16_t def_idx )
	{
		return def_idx == 0 || ( def_idx >= 41 && def_idx <= 49 ) || def_idx == 57 || def_idx == 59 || def_idx >= 500;
	}

	Vector3D get_aim_punch( C_CSPlayerPawn* pawn )
	{
		if ( !pawn )
			return { };
		__try {
			if ( void* svc = read_schema< void* >( pawn, "C_CSPlayerPawn", "m_pAimPunchServices" ) ) {
				const Vector3D pred   = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" );
				const Vector3D unpred = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" );
				return pred + unpred;
			}
			return read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_aimPunchAngle" );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return { };
		}
	}

	struct WeaponProps {
		std::uint16_t item_def       = 0;
		int           weapon_mode    = 0;
		int           num_bullets    = 1;
		float         inaccuracy     = 0.f;
		float         spread         = 0.f;
		float         recoil_index   = 0.f;
		int           base_damage    = 30;
		float         penetration    = 1.f;
		float         range          = 4096.f;
		float         range_modifier = 0.98f;
		float         armor_ratio    = 1.4f;
		float         hs_multiplier  = 4.f;
		bool          valid          = false;
	};

	WeaponProps query_weapon_props( C_CSWeapon* weapon )
	{
		WeaponProps props{ };
		if ( !weapon )
			return props;

		g_engine.resolve( );
		__try {
			out = f.seed( nullptr, &ang, tick );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_check_pawn_alive_team( C_CSPlayerPawn* target, C_CSPlayerPawn* local_pawn, const bool teammates )
	{
		if ( !target || !local_pawn )
			return false;
		__try {
			return target->IsEntityAlive( ) && ( teammates || target->GetTeamNum( ) != local_pawn->GetTeamNum( ) );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_read_pawn_health( C_CSPlayerPawn* pawn, bool& out_alive, int& out_hp )
	{
		if ( !pawn )
			return false;
		__try {
			out_alive = pawn->IsEntityAlive( );
			out_hp    = pawn->GetHealth( );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out_alive = false;
			out_hp    = 0;
			return false;
		}
	}

	void run_triggerbot( C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, CUserCmd* cmd, const WeaponProps& wp )
	{
		if ( !GET_VARIABLE( g_variables.m_triggerbot_enable, bool ) ||
		     !key_active( GET_VARIABLE( g_variables.m_triggerbot_key, key_bind_t ) ) ||
		     !wp.valid ) {
			g_trigger_holding = false;
			return;
		}

		Vector3D* view = cmd->GetViewAngles( );
		if ( !view )
			return;

		const Vector3D punch = get_aim_punch( local_pawn );
		const Vector3D aim   = clamp_pitch_yaw( *view + punch * 2.f );
		Vector3D fwd{ };
		angle_vectors( aim, fwd );

		const Vector3D start = local_pawn->GetEyePosition( );
		const Vector3D end   = start + fwd * wp.range;

		C_CSPlayerPawn* target = nullptr;
		int hitgroup           = HITGROUP_CHEST;
		Vector3D trace_pos     = end;
		const bool allow_awall = GET_VARIABLE( g_variables.m_triggerbot_autowall, bool );
		const int min_dmg      = GET_VARIABLE( g_variables.m_triggerbot_min_damage, int );
		const bool teammates   = GET_VARIABLE( g_variables.m_triggerbot_teammates, bool );
		const uint8_t local_team = local_pawn->GetTeamNum( );

		seh_trace_player_ray( local_pawn, start, end, target, hitgroup, trace_pos );

		// If direct ray hit a wall and autowall trigger is active, scan player entities along forward ray
		if ( !target && allow_awall ) {
			const auto entities = Cache::GetEntitiesFromCache( );
			float best_dist     = k_ray_dist;
			const std::vector< bool > all_groups( aim_group_count, true );
			std::vector< HitboxCapsule > caps;

			for ( const auto& entry : entities ) {
				CCSPlayerController* ctrl = nullptr;
				C_CSPlayerPawn* pawn      = nullptr;
				int ent_idx               = 0;
				Vector3D approx{ };
				if ( !seh_resolve_enemy_pawn( entry.pBaseEntity, local_ctrl, local_pawn, teammates, local_team, ctrl, pawn, ent_idx, approx ) )
					continue;
				if ( !build_hitbox_capsules( pawn, nullptr, all_groups, caps ) )
					continue;
				for ( const auto& cap : caps ) {
					if ( ray_segment_distance_sq( start, fwd, cap.a, cap.b ) <= cap.radius * cap.radius ) {
						const float d   = start.DistanceTo( cap.center );
						const float dmg = evaluate_point_damage( local_pawn, pawn, start, cap.center, wp, cap.hitgroup, true );
						if ( dmg >= static_cast< float >( min_dmg ) && d < best_dist ) {
							best_dist = d;
							target    = pawn;
							hitgroup  = cap.hitgroup;
							trace_pos = cap.center;
						}
					}
				}
			}
		}

		if ( !target || target == local_pawn || !seh_check_pawn_alive_team( target, local_pawn, teammates ) ) {
			g_trigger_holding = false;
			return;
		}

		if ( min_dmg > 1 ) {
			const float end_dist = start.DistanceTo( trace_pos );
			const Vector3D hit_p = start + fwd * std::max( 16.f, end_dist );
			const float dmg      = evaluate_point_damage( local_pawn, target, start, hit_p, wp, hitgroup, allow_awall );
			if ( dmg < static_cast< float >( min_dmg ) ) {
				g_trigger_holding = false;
				return;
			}
		}

		const float hc = GET_VARIABLE( g_variables.m_triggerbot_hitchance, float );
		if ( !check_trigger_hitchance( local_pawn, target, start, aim, wp, hc ) ) {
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

		CmdButtons::PressButton( cmd, IN_ATTACK );
		if ( !CmdButtons::AddSubtickPress( cmd, IN_ATTACK ) )
			cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}

	/* ---- botox csgo aim config: weapon class settings, hitbox groups, lethal body, rcs split, target lock ---- */
	enum e_aim_hitbox { aim_hb_head = 0, aim_hb_neck, aim_hb_chest, aim_hb_stomach, aim_hb_pelvis, aim_hb_arms, aim_hb_legs, aim_hb_max };
	enum e_aim_class { aim_class_pistol = 0, aim_class_heavy_pistol, aim_class_rifle, aim_class_smg, aim_class_sniper, aim_class_scout, aim_class_heavy, aim_class_max };

	// aim points: game hitbox centre by bone name, bone index fallback. group = menu hitbox it belongs to
	constexpr int k_points                         = 9;
	constexpr const char* k_point_names[ k_points ] = { "head_0", "neck_0", "spine_3", "spine_1", "pelvis", "arm_upper_l", "arm_upper_r", "leg_upper_l", "leg_upper_r" };
	constexpr int k_point_bones[ k_points ]         = { BONE_HEAD_0, BONE_NECK_0, BONE_SPINE_3, BONE_SPINE_1, BONE_PELVIS, BONE_ARM_UPPER_L, BONE_ARM_UPPER_R, BONE_LEG_UPPER_L, BONE_LEG_UPPER_R };
	constexpr int k_point_group[ k_points ]         = { aim_hb_head, aim_hb_neck, aim_hb_chest, aim_hb_stomach, aim_hb_pelvis, aim_hb_arms, aim_hb_arms, aim_hb_legs, aim_hb_legs };
	constexpr std::uint32_t k_body_points           = ( 1u << 2 ) | ( 1u << 3 ) | ( 1u << 4 ); // chest, stomach, pelvis

	constexpr float k_recoil_scale = 2.f; // weapon_recoil_scale

	// e_aim_class of a weapon, -1 = general ( csgo: no class = no aim )
	int weapon_class( const std::uint16_t def )
	{
		switch ( def ) {
		case 2: case 3: case 4: case 30: case 32: case 36: case 61: case 63: return aim_class_pistol; // elite fiveseven glock tec9 p2000 p250 usp cz75
		case 1: case 64: return aim_class_heavy_pistol;                                                 // deagle revolver
		case 7: case 8: case 10: case 13: case 16: case 39: case 60: return aim_class_rifle;            // ak aug famas galil m4a4 sg553 m4a1s
		case 17: case 19: case 23: case 24: case 26: case 33: case 34: return aim_class_smg;            // mac10 p90 mp5sd ump bizon mp7 mp9
		case 9: case 11: case 38: return aim_class_sniper;                                              // awp g3sg1 scar20
		case 40: return aim_class_scout;                                                                // ssg08
		case 14: case 25: case 27: case 28: case 29: case 35: return aim_class_heavy;                   // m249 xm1014 mag7 negev sawedoff nova
		default: return -1;
		}
	}

	bool var_bool( const std::uint32_t var, const std::size_t i )
	{
		const auto& v = GET_VARIABLE( var, std::vector< bool > );
		return i < v.size( ) && v[ i ];
	}

	float var_float( const std::uint32_t var, const std::size_t i, const float fallback )
	{
		const auto& v = GET_VARIABLE( var, std::vector< float > );
		return i < v.size( ) ? v[ i ] : fallback;
	}

	struct aim_settings_t
	{
		float fov = 0.f, smooth = 1.f, rcs = 0.f, hitchance = 0.f;
		std::uint32_t groups = 0; // e_aim_hitbox bits
		bool lethal = false, sniper = false;
	};

	// csgo scale_fov_with_scope: fov shrinks with the zoom ( m_iFOV 0 / >= 90 = unscoped )
	float scale_fov_with_scope( const float fov, C_CSPlayerPawn* pawn )
	{
		if ( fov <= 0.f || !GET_VARIABLE( g_variables.m_aimbot_scope_fov_scale, bool ) )
			return fov;
		void* const camera = read_schema< void* >( pawn, "C_BasePlayerPawn", "m_pCameraServices" );
		const float view   = static_cast< float >( read_schema< std::uint32_t >( camera, "CCSPlayerBase_CameraServices", "m_iFOV" ) );
		constexpr float base = 90.f;
		if ( view <= 0.f || view >= base )
			return fov;
		const float ratio = std::tan( view * 0.5f * k_rad ) / std::tan( base * 0.5f * k_rad );
		return std::atan( std::tan( ( std::min )( fov, 89.f ) * k_rad ) * ratio ) * k_deg;
	}

	aim_settings_t weapon_settings( const int cls, C_CSPlayerPawn* pawn )
	{
		aim_settings_t s{ };
		if ( cls < 0 || cls >= aim_class_max )
			return s;
		const bool own = var_bool( g_variables.m_aimbot_class_override, cls );
		s.fov    = own ? var_float( g_variables.m_aimbot_class_fov, cls, 5.f ) : GET_VARIABLE( g_variables.m_aimbot_fov, float );
		s.smooth = own ? var_float( g_variables.m_aimbot_class_smooth, cls, 5.f ) : GET_VARIABLE( g_variables.m_aimbot_smooth, float );
		s.rcs    = own ? var_float( g_variables.m_aimbot_class_rcs, cls, 100.f ) : GET_VARIABLE( g_variables.m_aimbot_general_rcs, float );
		s.lethal = own ? var_bool( g_variables.m_aimbot_class_lethal_body, cls ) : GET_VARIABLE( g_variables.m_aimbot_lethal_body, bool );
		s.hitchance = own ? var_float( g_variables.m_aimbot_class_hitchance, cls, 0.f ) : GET_VARIABLE( g_variables.m_aimbot_hitchance, float );
		for ( int g = 0; g < aim_hb_max; ++g )
			if ( own ? var_bool( g_variables.m_aimbot_class_hitboxes, cls * aim_hb_max + g ) : var_bool( g_variables.m_aimbot_hitboxes, g ) )
				s.groups |= 1u << g;
		if ( !s.groups ) // never scan nothing
			s.groups = 1u << aim_hb_head;
		s.sniper = cls == aim_class_sniper || cls == aim_class_scout;
		s.fov    = scale_fov_with_scope( s.fov, pawn );
		return s;
	}

	// csgo auto_wall scale_damage on the walk's raw hit damage. mp_damage_scale_* convars taken as 1
	float scale_damage( C_CSPlayerPawn* pawn, const int group, float damage )
	{
		float armor_ratio = 1.f, head_mult = 4.f;
		if ( C_CSWeapon* const weapon = Globals::ActiveWeapon ) {
			static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
			static const std::uint32_t o_ratio  = SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_flArmorRatio" );
			static const std::uint32_t o_head   = SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_flHeadshotMultiplier" );
			const auto vdata = subclass ? *reinterpret_cast< const std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 ) : 0;
			if ( vdata && o_ratio )
				armor_ratio = *reinterpret_cast< const float* >( vdata + o_ratio );
			if ( vdata && o_head )
				head_mult = *reinterpret_cast< const float* >( vdata + o_head );
		}
		void* const items = pawn->GetItemServcices( );
		const bool heavy  = read_schema< bool >( items, "CCSPlayer_ItemServices", "m_bHasHeavyArmor", false );
		const bool helmet = read_schema< bool >( items, "CCSPlayer_ItemServices", "m_bHasHelmet", false );

		switch ( group ) {
		case aim_hb_head: damage *= head_mult * ( heavy ? 0.5f : 1.f ); break;
		case aim_hb_stomach:
		case aim_hb_pelvis: damage *= 1.25f; break;
		case aim_hb_legs: damage *= 0.75f; break;
		default: break;
		}

		const int armor = pawn->GetArmor( );
		if ( armor > 0 && ( group == aim_hb_head ? helmet : group != aim_hb_legs ) ) {
			float heavy_bonus = 1.f, armor_bonus = 0.5f, ratio = armor_ratio * 0.5f;
			if ( heavy ) {
				heavy_bonus = 0.25f;
				armor_bonus = 0.33f;
				ratio *= 0.2f;
			}
			float to_health = damage * ratio;
			if ( ( damage - to_health ) * ( heavy_bonus * armor_bonus ) > static_cast< float >( armor ) )
				to_health = damage - static_cast< float >( armor ) / armor_bonus;
			damage = to_health;
		}
		return damage;
	}

	// last aimed target ( no target switching = the only one scanned ), switch delay after a kill.
	// a freed lock stays "recent" 1 s so a late player_death still finds it
	std::atomic< void* > g_lock{ nullptr };
	std::atomic< void* > g_recent{ nullptr };
	std::atomic< ULONGLONG > g_recent_until{ 0 };
	std::atomic< ULONGLONG > g_switch_block{ 0 };
	constexpr ULONGLONG k_lock_death_wait = 100; // ms, seen dead before its player_death

	void release_lock( )
	{
		if ( void* const was = g_lock.exchange( nullptr ) ) {
			g_recent.store( was );
			g_recent_until.store( GetTickCount64( ) + 1000 );
		}
	}

	// csgo rcs_track: own burst count ( m_iShotsFired clears on release ), punch left from the previous weapon never comped
	struct
	{
		int shots = 0, last_game_shots = 0;
		std::uint16_t weapon = 0;
		bool stale           = false;
		Vector3D applied{ }; // visible comp baked into the camera, unwound as the punch decays
	} g_rcs;

	constexpr float k_tick = 1.f / 64.f;

	float rcs_unwind( const float applied, const float want, const float dt )
	{
		if ( std::fabs( want ) >= std::fabs( applied ) )
			return want;
		const float max_step = ( std::max )( std::fabs( applied ) * ( 1.f - std::exp( -20.f * dt ) ), 20.f * dt );
		if ( std::fabs( applied - want ) <= max_step )
			return want;
		return applied + ( want > applied ? max_step : -max_step );
	}

	void write_cmd_angles( CUserCmd* cmd, Vector3D* base_view, const Vector3D& ang )
	{
		if ( base_view )
			*base_view = ang;
		if ( !cmd->CSGOUserCmd.InputHistoryEntry.pRep )
			return;
		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			if ( auto* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ]; hist && hist->ViewAngles ) {
				hist->ViewAngles->Angle = ang;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
		}
	}

	// pass 1 of a cmd plans, later passes ( mid-tick, view already moved by pass 1 ) replay it
	struct
	{
		std::uint32_t command = 0;
		bool valid = false, write = false, camera = false, ns = false, fire = false, scope = false;
		Vector3D angle{ };
	} g_pass;

	ULONGLONG switch_delay_ms( ) { return static_cast< ULONGLONG >( std::clamp( GET_VARIABLE( g_variables.m_aimbot_switch_delay, float ), 0.f, 1.f ) * 1000.f ); }

	void block_switch( const ULONGLONG ms )
	{
		const ULONGLONG until = GetTickCount64( ) + ms;
		ULONGLONG cur         = g_switch_block.load( );
		while ( cur < until && !g_switch_block.compare_exchange_weak( cur, until ) ) { }
	}

	// silent: last cmd's no-recoil aim, next cmd steps on from it ( restarting from the view = step never lands )
	struct
	{
		void* target          = nullptr;
		std::uint32_t command = 0;
		Vector3D input{ }, from{ }, aim{ };
		bool valid = false;
	} g_silent;

	bool g_aim_burst = false;           // aimbot aimed in this spray ( rcs only with aimbot )
	std::atomic< float > g_draw_fov{ 0.f };
}

void f_aimbot::setup( )
{
	g_engine.resolve( );
}

void f_aimbot::shutdown( )
{
	g_trigger_holding = false;
	g_humanizer.reset( );
}

void f_aimbot::on_frame_stage( int ) { }
void f_aimbot::on_override_view( CViewSetup* ) { }
void f_aimbot::on_paint( ) { n_grenade_aim::paint( ); }

void f_aimbot::on_render( ImDrawList* list )
{
	if ( !list || g_ctx.m_unloading || !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) || !GET_VARIABLE( g_variables.m_aimbot_draw_fov, bool ) )
		return;
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return;

	const float fov = g_draw_fov.load( ); // held weapon's class fov, set in create move
	if ( fov <= 0.f || fov >= 90.f )
		return;

	const float sw     = static_cast< float >( g_ctx.m_width );
	const float sh     = static_cast< float >( g_ctx.m_height );
	const float radius = std::tanf( fov * 0.5f * k_rad ) / std::tanf( 45.f * k_rad ) * ( sh * 0.5f );
	list->AddCircle( ImVec2( sw * 0.5f, sh * 0.5f ), radius, GET_VARIABLE( g_variables.m_aimbot_fov_color, c_color ).get_u32( ), 64, 1.f );
}

void f_aimbot::on_create_move( CUserCmd* cmd )
{
	if ( g_ctx.m_unloading || !cmd || !cmd->Base( ) )
		return;

	C_CSPlayerPawn* local_pawn      = Globals::LocalPlayerPawn;
	CCSPlayerController* local_ctrl = Globals::LocalPlayerController;
	if ( !local_pawn || !local_ctrl || !local_pawn->IsEntityAlive( ) ) {
		g_humanizer.reset( );
		g_prev_target_pawn = nullptr;
		return;
	}

	g_engine.resolve( );

	const auto entities = Cache::GetEntitiesFromCache( );
	const uint8_t local_team = local_pawn->GetTeamNum( );
	struct CandidateEntity {
		CCSPlayerController* ctrl = nullptr;
		C_CSPlayerPawn* pawn = nullptr;
		int ent_index = 0;
		float fov_est = 999.f;
		float dist = 0.f;
	};
	std::vector< CandidateEntity > candidates;
	candidates.reserve( 16 );
	const WeaponProps wp = query_weapon_props( Globals::ActiveWeapon );

	if ( GET_VARIABLE( g_variables.m_aimbot_backtrack, bool ) ) {
		for ( const auto& entry : entities ) {
			if ( !entry.pBaseEntity || entry.EntityIndex < 0 || entry.EntityIndex >= k_max_players )
				continue;
			CCSPlayerController* ctrl = nullptr;
			C_CSPlayerPawn* pawn = nullptr;
			int ent_idx = 0;
			Vector3D approx{ };
			if ( seh_resolve_enemy_pawn( entry.pBaseEntity, local_ctrl, local_pawn, true, local_team, ctrl, pawn, ent_idx, approx ) )
				record_player_snapshot( ent_idx % k_max_players, pawn );
		}
	}

	run_triggerbot( local_pawn, local_ctrl, cmd, wp );

	if ( !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) || !key_active( GET_VARIABLE( g_variables.m_aimbot_key, key_bind_t ) ) ) {
		g_humanizer.reset( );
		return;
	}
	if ( !wp.valid )
		return;
	if ( !GET_VARIABLE( g_variables.m_aimbot_ignore_flash, bool ) ) {
		const float flash_dur = read_schema< float >( local_pawn, "C_CSPlayerPawnBase", "m_flFlashDuration", 0.f );
		if ( flash_dur > 2.f )
			return;
	}
	}

	n_grenade_aim::latch( cmd );
	run_triggerbot( local_pawn, local_ctrl, cmd );

	Vector3D* base_view = cmd->GetViewAngles( );
	Vector3D* cam_view = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	const bool silent = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	Vector3D* active_view = ( !silent && cam_view ) ? cam_view : base_view;
	if ( !active_view )
		return;

		return;
	}

	const Vector3D original_cam = cam_view ? *cam_view : *active_view;
	const Vector3D local_eye = local_pawn->GetEyePosition( );
	const Vector3D punch = get_aim_punch( local_pawn );
	const float rcs_scale = GET_VARIABLE( g_variables.m_aimbot_rcs, bool ) ? GET_VARIABLE( g_variables.m_aimbot_rcs_scale, float ) : 0.f;
	const Vector3D cur_aim = clamp_pitch_yaw( *active_view + punch * rcs_scale );

	if ( g_prev_target_pawn ) {
		bool alive = false;
		int hp = 0;
		if ( seh_read_pawn_health( reinterpret_cast< C_CSPlayerPawn* >( g_prev_target_pawn ), alive, hp ) ) {
			if ( !alive && g_prev_target_hp > 0 ) {
				g_last_kill_time = std::chrono::steady_clock::now( );
				g_prev_target_hp = 0;
			}
		} else {
			g_prev_target_pawn = nullptr;
		}
	}

	const bool teammates     = GET_VARIABLE( g_variables.m_aimbot_teammates, bool );
	const bool vis_check     = GET_VARIABLE( g_variables.m_aimbot_vis_check, bool );
	const bool allow_awall = GET_VARIABLE( g_variables.m_aimbot_autowall, bool );
	const bool use_mp = GET_VARIABLE( g_variables.m_aimbot_multipoint, bool );
	const float mp_scale = GET_VARIABLE( g_variables.m_aimbot_multipoint_scale, float );
	const int min_dmg = std::max( 0, GET_VARIABLE( g_variables.m_aimbot_min_damage, int ) );
	const float req_hc = GET_VARIABLE( g_variables.m_aimbot_hitchance, float );
	const int target_mode = GET_VARIABLE( g_variables.m_aimbot_target_mode, int );
	const bool use_bt = GET_VARIABLE( g_variables.m_aimbot_backtrack, bool );
	const float bt_max_sec = std::clamp( GET_VARIABLE( g_variables.m_aimbot_backtrack_ms, float ), 0.f, 200.f ) * 0.001f;
	const auto& enabled_hb = GET_VARIABLE( g_variables.m_aimbot_hitboxes, std::vector< bool > );

	for ( const auto& entry : entities ) {
		CCSPlayerController* ctrl = nullptr;
		C_CSPlayerPawn* pawn = nullptr;
		int ent_idx = 0;
		Vector3D approx{ };
		if ( !seh_resolve_enemy_pawn( entry.pBaseEntity, local_ctrl, local_pawn, teammates, local_team, ctrl, pawn, ent_idx, approx ) )
			continue;

		const float d = local_eye.DistanceTo( approx );
		if ( d > wp.range + 64.f )
			continue;

		const float rough_fov = angle_fov( cur_aim, clamp_pitch_yaw( Math::CalculateAngle( local_eye, approx ) ) );
		if ( rough_fov > max_fov + 20.f )
			continue;
		locked_seen |= pawn == locked;
		if ( !scan || ( no_switch && locked && pawn != locked ) )
			continue;

		CandidateEntity ce{ };
		ce.ctrl = ctrl;
		ce.pawn = pawn;
		ce.ent_index = ent_idx;
		ce.fov_est = rough_fov;
		ce.dist = d;
		candidates.push_back( ce );
	}

	std::sort( candidates.begin( ), candidates.end( ), [ & ]( const CandidateEntity& a, const CandidateEntity& b ) {
		if ( target_mode == 2 )
			return a.dist < b.dist;
		return a.fov_est < b.fov_est;
	} );

	struct BestTarget {
		bool found = false;
		C_CSPlayerPawn* pawn = nullptr;
		int ent_index = 0;
		int tick_count = 0;
		Vector3D angle{ };
		Vector3D point{ };
		HitboxCapsule capsule{ };
		float fov = 999.f;
		float damage = 0.f;
		float dist = 99999.f;
	} best{ };
	best.fov = max_fov;

	const CGlobalVars* gv = Interfaces::GlobalVars( );
	const float now_time = gv ? gv->CurTime : 0.f;
	std::vector< HitboxCapsule > capsules;
	std::vector< Vector3D > scan_pts;

	for ( const auto& ce : candidates ) {
		const int delay_ms = GET_VARIABLE( g_variables.m_aimbot_target_delay_ms, int );
		if ( delay_ms > 0 && ce.pawn != g_prev_target_pawn ) {
			const auto ms = std::chrono::duration_cast< std::chrono::milliseconds >(
				std::chrono::steady_clock::now( ) - g_last_kill_time ).count( );
			if ( ms < delay_ms )
				continue;

		}

		// Evaluate current state + optional backtrack records
		std::vector< const LagRecord* > records_to_test;
		records_to_test.push_back( nullptr ); // nullptr = live state

		if ( use_bt && now_time > 0.f ) {
			const int hist_slot = ce.ent_index % k_max_players;
			const PlayerHistory& ph = g_history[ hist_slot ];
			if ( ph.pawn == ce.pawn ) {
				for ( int k = 0; k < k_backtrack_ticks; ++k ) {
					const LagRecord& rec = ph.records[ k ];
					if ( !rec.valid )
						continue;
					const float dt = now_time - rec.sim_time;
					if ( dt > 0.01f && dt <= bt_max_sec )
						records_to_test.push_back( &rec );
				}
			}
		}

		for ( const LagRecord* rec : records_to_test ) {
			if ( !build_hitbox_capsules( ce.pawn, rec, enabled_hb, capsules ) )
				continue;

			for ( const auto& cap : capsules ) {
				generate_multipoints( cap, local_eye, use_mp, mp_scale, scan_pts );
				for ( const auto& pt : scan_pts ) {
					const Vector3D ang = clamp_pitch_yaw( Math::CalculateAngle( local_eye, pt ) );
					const float fov    = angle_fov( cur_aim, ang );
					if ( fov > max_fov )
						continue;

					float dmg = 0.f;
					if ( vis_check || allow_awall || min_dmg > 0 ) {
						dmg = evaluate_point_damage( local_pawn, ce.pawn, local_eye, pt, wp, cap.hitgroup, allow_awall );
						const float req_dmg = static_cast< float >( std::max( min_dmg, 1 ) );
						if ( dmg < req_dmg )
							continue;
					} else {
						dmg = scale_cs2_damage( static_cast< float >( wp.base_damage ), wp, local_eye.DistanceTo( pt ), cap.hitgroup, 0, false );
					}

					const float dist_to_pt = local_eye.DistanceTo( pt );
					bool better            = !best.found;
					if ( !better ) {
						if ( target_mode == 1 )
							better = ( dmg > best.damage + 1.f ) || ( std::fabsf( dmg - best.damage ) <= 1.f && fov < best.fov );
						else if ( target_mode == 2 )
							better = dist_to_pt < best.dist;
						else
							better = fov < best.fov;
					}

					if ( better ) {
						best.found      = true;
						best.pawn       = ce.pawn;
						best.ent_index  = ce.ent_index;
						best.tick_count = rec ? TIME_TO_TICKS( rec->sim_time ) : 0;
						best.angle      = ang;
						best.point      = pt;
						best.capsule    = cap;
						best.fov        = fov;
						best.damage     = dmg;
						best.dist       = dist_to_pt;
					}
				}
			}
			// If live target produced a lethal/high-damage or low-FOV shot already, skip extra backtrack sweeps for speed
			if ( best.found && best.pawn == ce.pawn && !allow_awall )
				break;
		}

		// Early out in FOV mode when current closest entity already has an exact low-FOV lock
		if ( best.found && target_mode == 0 && best.fov < 0.75f )
			break;
	}

		if ( !best.found ) {
			const bool rcs_on = GET_VARIABLE( g_variables.m_aimbot_rcs, bool );
			const bool standalone = GET_VARIABLE( g_variables.m_aimbot_rcs_standalone, bool );
			const int rcs_start = std::max( 1, GET_VARIABLE( g_variables.m_aimbot_rcs_start, int ) );
			const int shots = local_pawn->GetShotsFired( );
			if ( rcs_on && ( cmd->IsHeld( IN_ATTACK ) || standalone ) && shots >= rcs_start ) {
				const Vector3D delta = ( punch - s_old_punch ) * rcs_scale;
				Vector3D rcs_a = clamp_pitch_yaw( *active_view - delta );
				if ( !silent && Interfaces::pCSGOInput )
					Interfaces::pCSGOInput->SetViewAngles( rcs_a );
				if ( base_view )
					*base_view = rcs_a;
			}
			s_old_punch = punch;
			g_humanizer.reset( );
		return;
	}
	g_aim_burst = true;

	g_prev_target_pawn = best.pawn;
	{
		bool alive = false;
		if ( !seh_read_pawn_health( best.pawn, alive, g_prev_target_hp ) )
			g_prev_target_hp = 0;
	}

	if ( GET_VARIABLE( g_variables.m_aimbot_autoscope, bool ) && is_sniper( wp.item_def ) &&
	     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
		CmdButtons::PressButton( cmd, IN_SECOND_ATTACK );
		return;
	}

	if ( GET_VARIABLE( g_variables.m_aimbot_autostop, bool ) ) {
		const Vector3D vel = local_pawn->GetAbsVelocity( );
		if ( std::sqrtf( vel.x * vel.x + vel.y * vel.y ) > 15.f )
			cmd->SetMove( 0.f, 0.f );
	}

	const Vector3D compensated = clamp_pitch_yaw( best.angle - punch * rcs_scale );
	const float smooth_val = silent ? 1.f : GET_VARIABLE( g_variables.m_aimbot_smooth, float );
	const int smooth_mode = silent ? 3 : GET_VARIABLE( g_variables.m_aimbot_smooth_mode, int );
	const float dt = TICK_INTERVAL;
	Vector3D aim_step = apply_smoothing( *active_view, compensated, best.pawn, smooth_val, smooth_mode, dt );
	const bool hc_ok = check_hitchance( local_eye, best.angle, best.capsule, wp, req_hc );
	const bool want_shoot = GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) && hc_ok;
	const bool firing = cmd->IsHeld( IN_ATTACK ) || want_shoot;
	Vector3D final_cmd_ang = aim_step;
	if ( GET_VARIABLE( g_variables.m_aimbot_nospread, bool ) && firing ) {
		const int p_tick = static_cast< int >( local_ctrl->GetTickBase( ) );
		final_cmd_ang = solve_nospread_angle( local_pawn, wp, aim_step, punch * rcs_scale, p_tick, cmd->Base( )->RandomSeed );
	}
	if ( !silent && Interfaces::pCSGOInput )
		Interfaces::pCSGOInput->SetViewAngles( clamp_pitch_yaw( final_cmd_ang ) );
	if ( base_view )
		*base_view = final_cmd_ang;
	write_input_history( cmd, final_cmd_ang, best.tick_count, best.ent_index );
	if ( silent || std::fabsf( normalize_yaw( final_cmd_ang.y - original_cam.y ) ) > 0.1f )
		apply_movement_fix( cmd, original_cam.y, final_cmd_ang.y );
	if ( want_shoot && Globals::ActiveWeapon && Globals::ActiveWeapon->GetClip( ) > 0 &&
	     Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) ) ) {
		CmdButtons::PressButton( cmd, IN_ATTACK );
		if ( !CmdButtons::AddSubtickPress( cmd, IN_ATTACK ) )
			cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}
}
