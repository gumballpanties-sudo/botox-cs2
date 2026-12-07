#define NOMINMAX
#include "aimbot.h"

#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../cmd_buttons.h"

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
#include <array>
#include <chrono>
#include <cmath>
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
			auto* ent      = reinterpret_cast< C_BaseEntity* >( weapon );
			props.item_def = ent->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
			if ( is_non_gun( props.item_def ) )
				return props;

			props.weapon_mode  = read_schema< int >( weapon, "C_CSWeaponBase", "m_weaponMode", 0 );
			props.recoil_index = read_schema< float >( weapon, "C_CSWeaponBase", "m_flRecoilIndex", 0.f );

			if ( g_engine.get_spread )
				props.spread = std::max( 0.f, g_engine.get_spread( weapon ) );
			if ( g_engine.get_inaccuracy ) {
				float dx = 0.f, dy = 0.f;
				props.inaccuracy = std::max( 0.f, g_engine.get_inaccuracy( weapon, &dx, &dy ) );
			}

			if ( g_engine.get_weapon_vdata ) {
				if ( void* vdata = g_engine.get_weapon_vdata( weapon ) ) {
					const int dmg    = read_schema< int >( vdata, "CCSWeaponBaseVData", "m_nDamage", 30 );
					const float pen  = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flPenetration", 1.f );
					const float rng  = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flRange", 4096.f );
					const float rmod = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flRangeModifier", 0.98f );
					const float ar   = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flArmorRatio", 1.4f );
					const float hsm  = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flHeadshotMultiplier", 4.f );
					const int nb     = read_schema< int >( vdata, "CCSWeaponBaseVData", "m_nNumBullets", 1 );

					if ( dmg > 0 && dmg < 500 )
						props.base_damage = dmg;
					if ( pen > 0.f && pen <= 10.f )
						props.penetration = pen;
					if ( rng > 100.f && rng <= 16384.f )
						props.range = rng;
					if ( rmod > 0.1f && rmod <= 1.f )
						props.range_modifier = rmod;
					if ( ar > 0.1f && ar <= 4.f )
						props.armor_ratio = ar;
					if ( hsm > 1.f && hsm <= 8.f )
						props.hs_multiplier = hsm;
					if ( nb >= 1 && nb <= 16 )
						props.num_bullets = nb;
				}
			}
			props.valid = true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			props.valid = false;
		}
		return props;
	}

	int map_hitbox_to_group( const int hitbox_index )
	{
		if ( hitbox_index == 0 )
			return aim_group_head;
		if ( hitbox_index == 1 )
			return aim_group_neck;
		if ( hitbox_index == 2 || hitbox_index == 3 )
			return aim_group_stomach;
		if ( hitbox_index >= 4 && hitbox_index <= 6 )
			return aim_group_chest;
		if ( hitbox_index >= 7 && hitbox_index <= 12 )
			return aim_group_legs;
		return aim_group_arms;
	}

	int map_hitbox_to_hitgroup( const int hitbox_index )
	{
		if ( hitbox_index == 0 )
			return HITGROUP_HEAD;
		if ( hitbox_index == 1 )
			return HITGROUP_NECK;
		if ( hitbox_index == 2 || hitbox_index == 3 )
			return HITGROUP_STOMACH;
		if ( hitbox_index >= 4 && hitbox_index <= 6 )
			return HITGROUP_CHEST;
		if ( hitbox_index == 7 || hitbox_index == 9 || hitbox_index == 11 )
			return HITGROUP_LEFTLEG;
		if ( hitbox_index == 8 || hitbox_index == 10 || hitbox_index == 12 )
			return HITGROUP_RIGHTLEG;
		if ( hitbox_index == 13 || hitbox_index == 15 || hitbox_index == 16 )
			return HITGROUP_LEFTARM;
		return HITGROUP_RIGHTARM;
	}

	float scale_cs2_damage( float damage, const WeaponProps& wp, const float distance, const int hitgroup, const int armor, const bool helmet )
	{
		damage *= std::powf( wp.range_modifier, distance / 500.f );

		switch ( hitgroup ) {
		case HITGROUP_HEAD: damage *= wp.hs_multiplier; break;
		case HITGROUP_STOMACH: damage *= 1.25f; break;
		case HITGROUP_LEFTLEG:
		case HITGROUP_RIGHTLEG: damage *= 0.75f; break;
		default: break;
		}

		const bool armored_hit = ( hitgroup == HITGROUP_HEAD && helmet ) ||
		                         hitgroup == HITGROUP_CHEST ||
		                         hitgroup == HITGROUP_STOMACH ||
		                         hitgroup == HITGROUP_NECK ||
		                         hitgroup == HITGROUP_LEFTARM ||
		                         hitgroup == HITGROUP_RIGHTARM;

		if ( armor > 0 && armored_hit ) {
			const float armor_ratio = wp.armor_ratio * 0.5f;
			float new_dmg           = damage * armor_ratio;
			if ( ( damage - new_dmg ) * 0.5f > static_cast< float >( armor ) )
				new_dmg = damage - static_cast< float >( armor ) * 2.f;
			damage = std::max( 0.f, new_dmg );
		}
		return damage;
	}

	// CS2 trace visibility + multi-wall penetration solver
	float evaluate_point_damage( C_CSPlayerPawn* local_pawn,
	                             C_CSPlayerPawn* target_pawn,
	                             const Vector3D& start,
	                             const Vector3D& end,
	                             const WeaponProps& wp,
	                             const int hitgroup,
	                             const bool allow_autowall )
	{
		if ( !local_pawn || !target_pawn )
			return 0.f;

		const Vector3D delta = end - start;
		const float total_dist = delta.Length( );
		if ( total_dist <= 1.f || total_dist > wp.range )
			return 0.f;
		const Vector3D dir = delta / total_dist;

		int target_armor = 0;
		bool target_helmet = false;
		__try {
			target_armor = target_pawn->GetArmor( );
			if ( auto* items = target_pawn->GetItemServcices( ) )
				target_helmet = items->HasHelmet( );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0.f;
		}

		float current_dmg   = static_cast< float >( wp.base_damage );
		float traveled      = 0.f;
		int   pen_count     = 0;
		Vector3D cur_start  = start;

		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };

		for ( int iter = 0; iter < 5; ++iter ) {
			CGameTrace tr{ };
			bool ok = false;
			__try {
				ok = TraceManager::TraceShape( cur_start, end, &ray, &filter, &tr );
			} __except ( EXCEPTION_EXECUTE_HANDLER ) {
				ok = false;
			}
			if ( !ok )
				return 0.f;

			const float seg_len = ( end - cur_start ).Length( ) * tr.Fraction;
			traveled += seg_len;

			if ( tr.Fraction > 0.985f || tr.Entity == target_pawn ) {
				return scale_cs2_damage( current_dmg, wp, traveled, hitgroup, target_armor, target_helmet );
			}

			if ( !allow_autowall || pen_count >= 4 || wp.penetration <= 0.1f )
				return 0.f;

			// Ignore hitting unrelated players unless shooting through them isn't desired
			if ( tr.Entity && tr.Entity != target_pawn ) {
				bool hit_player = false;
				__try {
					hit_player = tr.Entity->IsEntityPlayer( );
				} __except ( EXCEPTION_EXECUTE_HANDLER ) {
					hit_player = false;
				}
				if ( hit_player ) {
					cur_start = cur_start + dir * ( seg_len + 4.f );
					current_dmg *= 0.85f;
					++pen_count;
					continue;
				}
			}

			// Trace exit point through world brush geometry
			const Vector3D entry_pos = cur_start + dir * seg_len;
			bool found_exit          = false;
			Vector3D exit_pos        = entry_pos;

			CTraceFilter world_filter{ local_pawn, MASK_SHOT_BRUSHONLY, 3, 15 };
			for ( float step = 4.f; step <= 90.f; step += 6.f ) {
				const Vector3D probe = entry_pos + dir * step;
				if ( ( probe - start ).Length( ) >= total_dist ) {
					exit_pos   = end;
					found_exit = true;
					break;
				}
				CGameTrace exit_tr{ };
				bool tr_ok = false;
				__try {
					tr_ok = TraceManager::TraceShape( probe, entry_pos, &ray, &world_filter, &exit_tr );
				} __except ( EXCEPTION_EXECUTE_HANDLER ) {
					tr_ok = false;
				}
				if ( tr_ok && exit_tr.Fraction < 1.f && !exit_tr.AllSolid ) {
					exit_pos   = probe + ( entry_pos - probe ) * exit_tr.Fraction;
					found_exit = true;
					break;
				}
			}

			if ( !found_exit )
				return 0.f;

			const float thickness = ( exit_pos - entry_pos ).Length( );
			// Surface resistance factor approximated for walls; thinner walls lose far less energy
			const float mod      = ( tr.Contents & CONTENTS_WINDOW ) ? 0.90f : 0.65f;
			const float inv_pen  = std::max( 3.75f / wp.penetration, 0.f );
			const float lost_dmg = ( current_dmg * 0.16f + inv_pen * 3.f ) * ( 1.f / mod ) +
			                       ( thickness * thickness * inv_pen ) / ( 24.f * mod );

			current_dmg -= std::max( 0.f, lost_dmg );
			if ( current_dmg < 1.f )
				return 0.f;

			cur_start = exit_pos + dir * 0.5f;
			++pen_count;
		}
		return 0.f;
	}

	// Compact backtrack snapshot per pawn slot
	struct LagBone {
		Vector3D pos{ };
		float    quat[ 4 ]{ 0.f, 0.f, 0.f, 1.f };
	};

	struct LagRecord {
		bool     valid      = false;
		float    sim_time   = 0.f;
		Vector3D origin{ };
		int      bone_count = 0;
		LagBone  bones[ k_max_bones ]{ };
	};

	struct PlayerHistory {
		C_CSPlayerPawn* pawn = nullptr;
		int             head = 0;
		std::array< LagRecord, k_backtrack_ticks > records{ };
	};

	std::array< PlayerHistory, k_max_players > g_history{ };

	void record_player_snapshot( const int idx, C_CSPlayerPawn* pawn )
	{
		if ( idx < 0 || idx >= k_max_players || !pawn )
			return;

		PlayerHistory& ph = g_history[ idx ];
		if ( ph.pawn != pawn ) {
			ph.pawn = pawn;
			ph.head = 0;
			for ( auto& r : ph.records )
				r.valid = false;
		}

		__try {
			if ( !pawn->IsEntityAlive( ) ) {
				ph.records[ ph.head ].valid = false;
				return;
			}
			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node || read_schema< bool >( node, "CGameSceneNode", "m_bDormant", false ) )
				return;

			const float sim_time = read_schema< float >( pawn, "C_BaseEntity", "m_flSimulationTime", 0.f );
			const int prev_idx   = ( ph.head + k_backtrack_ticks - 1 ) % k_backtrack_ticks;
			if ( ph.records[ prev_idx ].valid && std::fabsf( ph.records[ prev_idx ].sim_time - sim_time ) < 1e-4f )
				return;

			if ( g_engine.calc_world_bones )
				g_engine.calc_world_bones( node, 0xFFFFFu );

			CBoneData* bone_arr = node->GetModelState( ).GetBoneData;
			if ( !bone_arr )
				return;

			LagRecord& rec = ph.records[ ph.head ];
			rec.valid      = true;
			rec.sim_time   = sim_time;
			rec.origin     = node->GetAbsOrigin( );
			rec.bone_count = k_max_bones;
			for ( int b = 0; b < k_max_bones; ++b ) {
				rec.bones[ b ].pos = bone_arr[ b ].position;
				const float* q     = reinterpret_cast< const float* >( &bone_arr[ b ].rotation );
				rec.bones[ b ].quat[ 0 ] = q[ 0 ];
				rec.bones[ b ].quat[ 1 ] = q[ 1 ];
				rec.bones[ b ].quat[ 2 ] = q[ 2 ];
				rec.bones[ b ].quat[ 3 ] = q[ 3 ];
			}
			ph.head = ( ph.head + 1 ) % k_backtrack_ticks;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	struct HitboxCapsule {
		Vector3D a{ };
		Vector3D b{ };
		Vector3D center{ };
		float    radius    = 3.f;
		int      hitgroup  = HITGROUP_HEAD;
		int      aim_group = aim_group_head;
	};

	bool build_hitbox_capsules( C_CSPlayerPawn* pawn,
	                            const LagRecord* lag_rec,
	                            const std::vector< bool >& enabled_groups,
	                            std::vector< HitboxCapsule >& out_capsules )
	{
		out_capsules.clear( );
		if ( !pawn )
			return false;

		__try {
			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node )
				return false;

			if ( !lag_rec && g_engine.calc_world_bones )
				g_engine.calc_world_bones( node, 0xFFFFFu );

			CBoneData* live_bones = lag_rec ? nullptr : node->GetModelState( ).GetBoneData;
			if ( !lag_rec && !live_bones )
				return false;

			const int hb_set_idx = read_schema< int >( pawn, "C_BaseAnimating", "m_nHitboxSet", 0 );
			CHitboxSet* hb_set   = g_engine.get_hitbox_set ? g_engine.get_hitbox_set( pawn, hb_set_idx ) : nullptr;

			if ( hb_set && hb_set->Hitboxes.data && hb_set->Hitboxes.size > 0 && hb_set->Hitboxes.size <= 32 && g_engine.lookup_bone ) {
				for ( int i = 0; i < hb_set->Hitboxes.size; ++i ) {
					const CHitbox& hb = hb_set->Hitboxes.data[ i ];
					const int grp     = map_hitbox_to_group( i );
					if ( grp < static_cast< int >( enabled_groups.size( ) ) && !enabled_groups[ grp ] )
						continue;

					const int bone_idx = g_engine.lookup_bone( pawn, hb.BoneName );
					if ( bone_idx < 0 || bone_idx >= k_max_bones )
						continue;

					Vector3D bone_pos{ };
					const float* bone_quat = nullptr;
					if ( lag_rec ) {
						bone_pos  = lag_rec->bones[ bone_idx ].pos;
						bone_quat = lag_rec->bones[ bone_idx ].quat;
					} else {
						bone_pos  = live_bones[ bone_idx ].position;
						bone_quat = reinterpret_cast< const float* >( &live_bones[ bone_idx ].rotation );
					}

					HitboxCapsule cap{ };
					cap.a         = rotate_by_quat( hb.Mins, bone_quat ) + bone_pos;
					cap.b         = rotate_by_quat( hb.Maxs, bone_quat ) + bone_pos;
					cap.center    = ( cap.a + cap.b ) * 0.5f;
					cap.radius    = ( hb.Radius > 0.5f ) ? hb.Radius : 3.f;
					cap.hitgroup  = ( hb.GroupID > 0 && hb.GroupID < HITGROUP_COUNT ) ? hb.GroupID : map_hitbox_to_hitgroup( i );
					cap.aim_group = grp;
					out_capsules.push_back( cap );
				}
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out_capsules.clear( );
		}

		// Fallback to known CS2 skeleton bone positions if HitboxSet wasn't resolved
		if ( out_capsules.empty( ) ) {
			struct FallbackBone { int bone; int grp; int hg; float rad; };
			static constexpr FallbackBone k_fb[] = {
				{ BONE_HEAD_0, aim_group_head, HITGROUP_HEAD, 3.8f },
				{ BONE_NECK_0, aim_group_neck, HITGROUP_NECK, 3.2f },
				{ BONE_SPINE_3, aim_group_chest, HITGROUP_CHEST, 5.5f },
				{ BONE_SPINE_1, aim_group_stomach, HITGROUP_STOMACH, 5.5f },
				{ BONE_ARM_UPPER_L, aim_group_arms, HITGROUP_LEFTARM, 3.0f },
				{ BONE_ARM_UPPER_R, aim_group_arms, HITGROUP_RIGHTARM, 3.0f },
				{ BONE_LEG_UPPER_L, aim_group_legs, HITGROUP_LEFTLEG, 3.6f },
				{ BONE_LEG_UPPER_R, aim_group_legs, HITGROUP_RIGHTLEG, 3.6f },
			};
			__try {
				CGameSceneNode* node = pawn->GetSceneNode( );
				CBoneData* live      = lag_rec ? nullptr : ( node ? node->GetModelState( ).GetBoneData : nullptr );
				for ( const auto& f : k_fb ) {
					if ( f.grp < static_cast< int >( enabled_groups.size( ) ) && !enabled_groups[ f.grp ] )
						continue;
					Vector3D p = lag_rec ? lag_rec->bones[ f.bone ].pos : ( live ? live[ f.bone ].position : Vector3D{ } );
					if ( p.IsZero( ) )
						continue;
					HitboxCapsule cap{ p, p, p, f.rad, f.hg, f.grp };
					out_capsules.push_back( cap );
				}
			} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			}
		}
		return !out_capsules.empty( );
	}

	// Multipoint ring around hitbox center using cardinal + diagonal scales (0.375 / 0.625)
	void generate_multipoints( const HitboxCapsule& cap,
	                           const Vector3D& eye_pos,
	                           const bool use_multipoint,
	                           const float scale_pct,
	                           std::vector< Vector3D >& out_pts )
	{
		out_pts.clear( );
		out_pts.push_back( cap.center );
		if ( !use_multipoint )
			return;

		const float s = std::clamp( scale_pct * 0.01f, 0.f, 0.95f );
		if ( s < 0.05f )
			return;

		const Vector3D fwd = ( cap.center - eye_pos ).Normalize( );
		const Vector3D world_up{ 0.f, 0.f, 1.f };
		Vector3D right = cross_vec( fwd, world_up );
		if ( right.Length( ) < 1e-4f )
			right = cross_vec( fwd, Vector3D{ 0.f, 1.f, 0.f } );
		right          = right.Normalize( );
		const Vector3D up = cross_vec( right, fwd ).Normalize( );

		const float r      = cap.radius * s;
		const float d_high = r * 0.625f;
		const float d_low  = r * 0.375f;

		// Primary cardinal points on perpendicular plane
		out_pts.push_back( cap.center + right * r );
		out_pts.push_back( cap.center - right * r );
		out_pts.push_back( cap.center + up * r );
		out_pts.push_back( cap.center - up * r );

		// Diagonal tangents on head/chest/stomach for edge peaking
		if ( cap.aim_group == aim_group_head || cap.aim_group == aim_group_chest || cap.aim_group == aim_group_stomach ) {
			out_pts.push_back( cap.center + right * d_high + up * d_high );
			out_pts.push_back( cap.center - right * d_high + up * d_high );
			out_pts.push_back( cap.center + right * d_low - up * d_low );
			out_pts.push_back( cap.center - right * d_low - up * d_low );
		}
	}

	// 256-seed spread simulation table cached per weapon state
	struct SpreadSampleCache {
		std::uint16_t item_def  = 0;
		int           mode      = -1;
		float         inacc     = -1.f;
		float         spread    = -1.f;
		float         recoil    = -1.f;
		bool          valid     = false;
		std::array< float, k_hitchance_seeds > sx{ };
		std::array< float, k_hitchance_seeds > sy{ };
	};
	SpreadSampleCache g_hc_cache{ };

	void build_hitchance_samples( const WeaponProps& wp )
	{
		if ( g_hc_cache.valid &&
		     g_hc_cache.item_def == wp.item_def &&
		     g_hc_cache.mode == wp.weapon_mode &&
		     std::fabsf( g_hc_cache.inacc - wp.inaccuracy ) < 1e-6f &&
		     std::fabsf( g_hc_cache.spread - wp.spread ) < 1e-6f &&
		     std::fabsf( g_hc_cache.recoil - wp.recoil_index ) < 1e-5f ) {
			return;
		}

		if ( !g_engine.random_seed || !g_engine.random_float )
			return;

		for ( int i = 0; i < k_hitchance_seeds; ++i ) {
			g_engine.random_seed( i + 1 );
			float r1     = g_engine.random_float( 0.f, 1.f );
			const float t1 = g_engine.random_float( 0.f, k_two_pi );
			float r2     = g_engine.random_float( 0.f, 1.f );
			const float t2 = g_engine.random_float( 0.f, k_two_pi );

			// Negev ramp & Revolver secondary recoil handling matching CS2 CalculateSpread
			if ( wp.item_def == 28 && wp.recoil_index < 3.f ) {
				float factor = 1.f - r2 * r2;
				for ( int k = 3; k > static_cast< int >( wp.recoil_index ); --k )
					factor *= factor;
				r2 = 1.f - factor;
			} else if ( wp.item_def == 64 && wp.weapon_mode == 1 ) {
				r1 = 1.f - r1 * r1;
			}

			g_hc_cache.sx[ i ] = std::cosf( t1 ) * ( r1 * wp.inaccuracy ) + std::cosf( t2 ) * ( r2 * wp.spread );
			g_hc_cache.sy[ i ] = std::sinf( t1 ) * ( r1 * wp.inaccuracy ) + std::sinf( t2 ) * ( r2 * wp.spread );
		}

		g_hc_cache.item_def = wp.item_def;
		g_hc_cache.mode     = wp.weapon_mode;
		g_hc_cache.inacc    = wp.inaccuracy;
		g_hc_cache.spread   = wp.spread;
		g_hc_cache.recoil   = wp.recoil_index;
		g_hc_cache.valid    = true;
	}

	bool check_hitchance( const Vector3D& eye_pos,
	                      const Vector3D& aim_angle,
	                      const HitboxCapsule& capsule,
	                      const WeaponProps& wp,
	                      const float required_hc )
	{
		if ( required_hc <= 0.f )
			return true;

		if ( wp.inaccuracy + wp.spread <= 1e-5f )
			return true;

		build_hitchance_samples( wp );
		if ( !g_hc_cache.valid )
			return true;

		Vector3D fwd{ }, right{ }, up{ };
		angle_vectors( aim_angle, fwd, &right, &up );

		const int needed      = static_cast< int >( std::ceilf( std::clamp( required_hc, 0.f, 100.f ) * 0.01f * k_hitchance_seeds ) );
		const int max_misses  = k_hitchance_seeds - needed;
		const float rad_sq    = ( capsule.radius * 0.98f ) * ( capsule.radius * 0.98f );

		int hits   = 0;
		int misses = 0;

		for ( int i = 0; i < k_hitchance_seeds; ++i ) {
			const Vector3D dir = ( fwd + right * g_hc_cache.sx[ i ] + up * g_hc_cache.sy[ i ] ).Normalize( );
			if ( ray_segment_distance_sq( eye_pos, dir, capsule.a, capsule.b ) <= rad_sq ) {
				if ( ++hits >= needed )
					return true;
			} else {
				if ( ++misses > max_misses )
					return false;
			}
		}
		return hits >= needed;
	}

	// Triggerbot spread check: traces center + sampled spread rays against target entity hitbox
	bool check_trigger_hitchance( C_CSPlayerPawn* local_pawn,
	                              C_CSPlayerPawn* target_pawn,
	                              const Vector3D& eye_pos,
	                              const Vector3D& aim_angle,
	                              const WeaponProps& wp,
	                              const float required_hc )
	{
		if ( required_hc <= 0.f || wp.inaccuracy + wp.spread <= 1e-5f )
			return true;

		build_hitchance_samples( wp );
		if ( !g_hc_cache.valid )
			return true;

		// Build all active capsules on target_pawn for fast geometric hit verification
		static const std::vector< bool > all_groups( aim_group_count, true );
		std::vector< HitboxCapsule > caps;
		if ( !build_hitbox_capsules( target_pawn, nullptr, all_groups, caps ) )
			return true;

		Vector3D fwd{ }, right{ }, up{ };
		angle_vectors( aim_angle, fwd, &right, &up );

		const int needed     = static_cast< int >( std::ceilf( std::clamp( required_hc, 0.f, 100.f ) * 0.01f * k_hitchance_seeds ) );
		const int max_misses = k_hitchance_seeds - needed;
		int hits             = 0;
		int misses           = 0;

		for ( int i = 0; i < k_hitchance_seeds; ++i ) {
			const Vector3D dir = ( fwd + right * g_hc_cache.sx[ i ] + up * g_hc_cache.sy[ i ] ).Normalize( );
			bool any_hit       = false;
			for ( const auto& cap : caps ) {
				const float r_sq = cap.radius * cap.radius;
				if ( ray_segment_distance_sq( eye_pos, dir, cap.a, cap.b ) <= r_sq ) {
					any_hit = true;
					break;
				}
			}
			if ( any_hit ) {
				if ( ++hits >= needed )
					return true;
			} else {
				if ( ++misses > max_misses )
					return false;
			}
		}
		return hits >= needed;
	}

	int bitrev6( const int v )
	{
		int r = 0;
		for ( int i = 0; i < 6; ++i )
			r = ( r << 1 ) | ( ( v >> i ) & 1 );
		return r;
	}

	// CS2 subtick seed-convergent nospread (roll-slot fixed-point solver + yaw search fallback)
	Vector3D solve_nospread_angle( C_CSPlayerPawn* local_pawn,
	                               const WeaponProps& wp,
	                               const Vector3D& aim_angle,
	                               const Vector3D& punch,
	                               const int player_tick,
	                               const int cmd_seed )
	{
		if ( wp.inaccuracy + wp.spread <= 1e-5f || wp.inaccuracy + wp.spread > 0.5f )
			return clamp_pitch_yaw( aim_angle );

		// Primary path: seed-convergent solver matching CS2 ComputeRandomSeed + CalculateSpread
		if ( g_engine.compute_seed && g_engine.calc_spread ) {
			auto compute_spread_xy = [ & ]( const int seed, float& out_sx, float& out_sy ) -> bool {
				float sx[ 64 ]{ };
				float sy[ 64 ]{ };
				__try {
					g_engine.calc_spread(
						wp.item_def, wp.num_bullets, wp.weapon_mode, seed + 1,
						wp.inaccuracy, wp.spread, wp.recoil_index, sx, sy );
				} __except ( EXCEPTION_EXECUTE_HANDLER ) {
					return false;
				}
				out_sx = sx[ 0 ];
				out_sy = sy[ 0 ];
				return std::isfinite( out_sx ) && std::isfinite( out_sy );
			};

			auto eval_seed = [ & ]( const Vector3D& cand ) -> int {
				const Vector3D view_with_punch = normalize_angles( cand + punch );
				__try {
					return static_cast< int >( g_engine.compute_seed( local_pawn, &view_with_punch, player_tick + 1 ) );
				} __except ( EXCEPTION_EXECUTE_HANDLER ) {
					return -1;
				}
			};

			// Iterate across 64 6-bit bitreversed roll slots until seed converges (<= 24 iters per slot)
			for ( int slot = 0; slot < 64; ++slot ) {
				const float roll_rad = static_cast< float >( bitrev6( slot ) ) * ( k_two_pi / 64.f );
				const float ref_roll = roll_rad * k_deg;
				Vector3D cur         = clamp_pitch_yaw( aim_angle );
				cur.z                = normalize_yaw( ref_roll );

				int seed = eval_seed( cur );
				if ( seed == -1 )
					break;

				for ( int iter = 0; iter < 24; ++iter ) {
					float sx = 0.f, sy = 0.f;
					if ( !compute_spread_xy( seed, sx, sy ) )
						break;

					// Apply roll rotation to spread offset then invert pitch/yaw/roll
					const float cr = std::cosf( roll_rad );
					const float sr = std::sinf( roll_rad );
					const float rx = sx * cr - sy * sr;
					const float ry = sx * sr + sy * cr;

					Vector3D fwd{ }, right{ }, up{ };
					angle_vectors( aim_angle, fwd, &right, &up );
					const Vector3D target_dir = ( fwd - right * rx - up * ry ).Normalize( );
					Vector3D next             = vector_angles( target_dir );
					next.z                    = normalize_yaw( -std::atan2f( sx, sy ) * k_deg + ref_roll );

					const int new_seed = eval_seed( next );
					if ( new_seed == seed )
						return normalize_angles( next );
					seed = new_seed;
					cur  = next;
				}
			}

			// Roll-free 720-step yaw search fallback (0.5 deg increments)
			for ( int step = 0; step < 720; ++step ) {
				const float test_yaw = normalize_yaw( -180.f + static_cast< float >( step ) * 0.5f );
				Vector3D probe{ aim_angle.x, test_yaw, 0.f };
				const int seed = eval_seed( probe );
				if ( seed == -1 )
					break;

				float sx = 0.f, sy = 0.f;
				if ( !compute_spread_xy( seed, sx, sy ) )
					continue;

				Vector3D fwd{ }, right{ }, up{ };
				angle_vectors( aim_angle, fwd, &right, &up );
				const Vector3D corrected = ( fwd - right * sx - up * sy ).Normalize( );
				Vector3D candidate       = vector_angles( corrected );
				candidate.z              = normalize_yaw( -std::atan2f( sx, sy ) * k_deg );

				if ( eval_seed( candidate ) == seed )
					return normalize_angles( candidate );
			}
		}

		// Direct deterministic cmd_seed compensation fallback
		if ( g_engine.random_seed && g_engine.random_float ) {
			g_engine.random_seed( cmd_seed + 1 );
			const float r1 = g_engine.random_float( 0.f, 1.f );
			const float t1 = g_engine.random_float( 0.f, k_two_pi );
			const float r2 = g_engine.random_float( 0.f, 1.f );
			const float t2 = g_engine.random_float( 0.f, k_two_pi );

			const float sx = std::cosf( t1 ) * ( r1 * wp.inaccuracy ) + std::cosf( t2 ) * ( r2 * wp.spread );
			const float sy = std::sinf( t1 ) * ( r1 * wp.inaccuracy ) + std::sinf( t2 ) * ( r2 * wp.spread );

			Vector3D fwd{ }, right{ }, up{ };
			angle_vectors( aim_angle, fwd, &right, &up );
			const Vector3D dir = ( fwd - right * sx - up * sy ).Normalize( );
			return clamp_pitch_yaw( vector_angles( dir ) );
		}

		return clamp_pitch_yaw( aim_angle );
	}

	// Physics spring-damper + micro-tremor humanizer state
	struct HumanizerState {
		Vector3D velocity{ };
		Vector3D tremor{ };
		float    tremor_timer    = 0.f;
		float    total_dist      = 0.f;
		void*    last_target     = nullptr;
		float    subpixel_x      = 0.f;
		float    subpixel_y      = 0.f;
		std::mt19937 rng{ 0x5A17D3A1u };

		void reset( )
		{
			velocity     = { };
			tremor       = { };
			tremor_timer = 0.f;
			total_dist   = 0.f;
			last_target  = nullptr;
			subpixel_x   = 0.f;
			subpixel_y   = 0.f;
		}
	};
	HumanizerState g_humanizer{ };

	// Quantize angular delta to CS2 m_yaw/m_pitch/sensitivity discrete mouse pixel steps
	Vector3D quantize_to_mouse_steps( const Vector3D& current, const Vector3D& desired )
	{
		float m_yaw   = 0.022f;
		float m_pitch = 0.022f;
		float sens    = 1.f;
		if ( Interfaces::pConVar ) {
			if ( CConVar* v = Interfaces::pConVar->FindVar( "m_yaw" ); v && v->value.fl > 0.f )
				m_yaw = v->value.fl;
			if ( CConVar* v = Interfaces::pConVar->FindVar( "m_pitch" ); v && v->value.fl > 0.f )
				m_pitch = v->value.fl;
			if ( CConVar* v = Interfaces::pConVar->FindVar( "sensitivity" ); v && v->value.fl > 0.f )
				sens = v->value.fl;
		}

		const float step_x = m_pitch * sens;
		const float step_y = m_yaw * sens;
		if ( step_x <= 1e-6f || step_y <= 1e-6f )
			return desired;

		const float dp = desired.x - current.x;
		const float dy = normalize_yaw( desired.y - current.y );

		g_humanizer.subpixel_x += dp / step_x;
		g_humanizer.subpixel_y += dy / step_y;

		const int px = static_cast< int >( std::truncf( g_humanizer.subpixel_x ) );
		const int py = static_cast< int >( std::truncf( g_humanizer.subpixel_y ) );

		g_humanizer.subpixel_x -= static_cast< float >( px );
		g_humanizer.subpixel_y -= static_cast< float >( py );

		Vector3D out = current;
		out.x += static_cast< float >( px ) * step_x;
		out.y += static_cast< float >( py ) * step_y;
		return clamp_pitch_yaw( out );
	}

	Vector3D apply_smoothing( const Vector3D& current,
	                          const Vector3D& target,
	                          void* target_entity,
	                          const float smooth_val,
	                          const int mode,
	                          const float dt )
	{
		if ( mode == 3 || smooth_val <= 1.f ) {
			g_humanizer.reset( );
			return clamp_pitch_yaw( target );
		}

		const float dp   = target.x - current.x;
		const float dy   = normalize_yaw( target.y - current.y );
		const float dist = std::sqrtf( dp * dp + dy * dy );
		if ( dist < 0.001f )
			return clamp_pitch_yaw( target );

		if ( target_entity != g_humanizer.last_target ) {
			g_humanizer.last_target = target_entity;
			g_humanizer.total_dist  = dist;
		}
		if ( g_humanizer.total_dist < dist )
			g_humanizer.total_dist = dist;

		// Mode 0: classic linear smoothing
		if ( mode == 0 ) {
			Vector3D out{ current.x + dp / smooth_val, current.y + dy / smooth_val, 0.f };
			return clamp_pitch_yaw( out );
		}

		// Mode 1: randomized smooth [65..100]% with subtle jitter
		if ( mode == 1 ) {
			std::uniform_real_distribution< float > rnd_factor( 0.65f, 1.f );
			std::uniform_real_distribution< float > rnd_jitter( -0.04f, 0.04f );
			const float eff_s = std::max( 1.f, smooth_val * rnd_factor( g_humanizer.rng ) );
			Vector3D out{
				current.x + dp / eff_s + rnd_jitter( g_humanizer.rng ) * std::min( dist, 1.f ),
				current.y + dy / eff_s + rnd_jitter( g_humanizer.rng ) * std::min( dist, 1.f ),
				0.f
			};
			return clamp_pitch_yaw( out );
		}

		// Mode 2: sinusoidal curve easing
		if ( mode == 2 ) {
			const float t     = std::clamp( 1.f - smooth_val / 30.f, 0.05f, 0.95f );
			const float gain  = std::clamp( std::sinf( t * t * k_pi * 0.5f ) + ( 1.f / smooth_val ) * 0.5f, 0.03f, 1.f );
			Vector3D out{ current.x + dp * gain, current.y + dy * gain, 0.f };
			return clamp_pitch_yaw( out );
		}

		// Mode 4: 32-substep 2nd-order spring-damper physics + arc curve + micro-tremor
		const float step_dt    = std::clamp( dt, 0.002f, 0.05f );
		const float stiff_pct  = std::clamp( GET_VARIABLE( g_variables.m_aimbot_humanize_stiffness, float ), 5.f, 100.f );
		const float damp_pct   = std::clamp( GET_VARIABLE( g_variables.m_aimbot_humanize_damping, float ), 20.f, 150.f );
		const float curve_pct  = std::clamp( GET_VARIABLE( g_variables.m_aimbot_humanize_curve, float ), 0.f, 100.f );
		const bool  use_tremor = GET_VARIABLE( g_variables.m_aimbot_humanize_tremor, bool );

		// Scale spring omega from both humanizer stiffness and overall smooth slider
		const float smooth_scale = 1.f / std::max( 1.f, smooth_val * 0.35f );
		const float omega        = ( 10.f + ( stiff_pct * 0.01f ) * 50.f ) * smooth_scale;
		const float k_spring     = omega * omega;
		const float zeta         = 0.5f + ( damp_pct * 0.01f ) * 0.6f;
		const float c_damp       = 2.f * zeta * omega;

		// Perpendicular subtle arc scaled by sinusoidal progression along path
		const float progress  = std::clamp( 1.f - dist / std::max( g_humanizer.total_dist, 0.01f ), 0.f, 1.f );
		const float arc_amp   = std::sinf( progress * k_pi ) * ( curve_pct * 0.003f ) * std::min( dist, 15.f );
		const float inv_dist  = 1.f / dist;
		const float perp_p    = -dy * inv_dist;
		const float perp_y    = dp * inv_dist;

		// Update 0.04s low-pass filtered micro-tremor
		if ( use_tremor ) {
			g_humanizer.tremor_timer += step_dt;
			if ( g_humanizer.tremor_timer >= 0.04f ) {
				g_humanizer.tremor_timer = 0.f;
				std::uniform_real_distribution< float > rnd( -1.f, 1.f );
				const float scale = ( 0.015f + curve_pct * 0.0005f ) * std::clamp( dist * 0.2f, 0.1f, 1.f );
				g_humanizer.tremor.x = g_humanizer.tremor.x * 0.7f + rnd( g_humanizer.rng ) * scale * 0.3f;
				g_humanizer.tremor.y = g_humanizer.tremor.y * 0.7f + rnd( g_humanizer.rng ) * scale * 0.3f;
			}
		} else {
			g_humanizer.tremor = { };
		}

		// Relative position starts at 0 heading toward delta (dp, dy) + arc
		float pos_p = 0.f;
		float pos_y = 0.f;
		const float goal_p = dp + perp_p * arc_amp + g_humanizer.tremor.x;
		const float goal_y = dy + perp_y * arc_amp + g_humanizer.tremor.y;

		const float sub_dt = step_dt / 32.f;
		for ( int s = 0; s < 32; ++s ) {
			const float acc_p = k_spring * ( goal_p - pos_p ) - c_damp * g_humanizer.velocity.x;
			const float acc_y = k_spring * ( goal_y - pos_y ) - c_damp * g_humanizer.velocity.y;

			pos_p += g_humanizer.velocity.x * sub_dt + 0.5f * acc_p * sub_dt * sub_dt;
			pos_y += g_humanizer.velocity.y * sub_dt + 0.5f * acc_y * sub_dt * sub_dt;

			g_humanizer.velocity.x += acc_p * sub_dt;
			g_humanizer.velocity.y += acc_y * sub_dt;
		}

		Vector3D next{ current.x + pos_p, current.y + pos_y, 0.f };
		return quantize_to_mouse_steps( current, clamp_pitch_yaw( next ) );
	}

	void apply_movement_fix( CUserCmd* cmd, const float wish_yaw, const float cmd_yaw )
	{
		CBaseUserCmdPB* base = cmd->Base( );
		if ( !base )
			return;
		const float fwd  = base->ForwardMove;
		const float side = base->SideMove;
		if ( std::fabsf( fwd ) < 1e-4f && std::fabsf( side ) < 1e-4f )
			return;

		const float delta    = ( cmd_yaw - wish_yaw ) * k_rad;
		const float c        = std::cosf( delta );
		const float s        = std::sinf( delta );
		const float new_fwd  = std::clamp( fwd * c + side * s, -1.f, 1.f );
		const float new_side = std::clamp( -fwd * s + side * c, -1.f, 1.f );
		cmd->SetMove( new_fwd, new_side );
	}

	void write_input_history( CUserCmd* cmd, const Vector3D& view_angles, const int target_tick, const int target_ent_idx )
	{
		if ( !cmd || !cmd->CSGOUserCmd.InputHistoryEntry.pRep )
			return;

		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			CSGOInputHistoryEntryPB* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ];
			if ( !hist )
				continue;
			if ( hist->ViewAngles ) {
				hist->ViewAngles->Angle = view_angles;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
			if ( target_tick > 0 ) {
				hist->PlayerTickCount = target_tick;
				hist->SetBits( INPUT_HISTORY_BITS_PLAYER_TICK_COUNT );
			}
			if ( target_ent_idx > 0 ) {
				hist->TargetEntIndex = target_ent_idx;
				hist->SetBits( INPUT_HISTORY_BITS_TARGET_ENT_INDEX );
			}
		}
		cmd->CSGOUserCmd.Attack1StartHistoryIndex = 0;
		cmd->CSGOUserCmd.SetBits( 0x20u );
	}

	// Triggerbot state
	std::chrono::steady_clock::time_point g_trigger_first_hit{ };
	bool                                  g_trigger_holding = false;

	// Target switch cooldown after killing / losing target
	std::chrono::steady_clock::time_point g_last_kill_time{ };
	void*                                 g_prev_target_pawn = nullptr;
	int                                   g_prev_target_hp   = 0;

	// POD-only SEH leaf helpers (no C++ object unwinding allowed alongside __try)
	bool seh_trace_player_ray( C_CSPlayerPawn* local_pawn,
	                           const Vector3D& start,
	                           const Vector3D& end,
	                           C_CSPlayerPawn*& out_pawn,
	                           int& out_hitgroup,
	                           Vector3D& out_pos )
	{
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( !TraceManager::TraceShape( start, end, &ray, &filter, &trace ) )
				return false;
			out_pos = trace.Position;
			if ( trace.Entity && trace.Entity->IsEntityPlayer( ) ) {
				out_pawn = reinterpret_cast< C_CSPlayerPawn* >( trace.Entity );
				if ( trace.Hitbox && trace.Hitbox->GroupID > 0 && trace.Hitbox->GroupID < HITGROUP_COUNT )
					out_hitgroup = trace.Hitbox->GroupID;
				return true;
			}
			return false;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out_pawn = nullptr;
			return false;
		}
	}

	bool seh_resolve_enemy_pawn( C_BaseEntity* base_ent,
	                             CCSPlayerController* local_ctrl,
	                             C_CSPlayerPawn* local_pawn,
	                             const bool teammates,
	                             const uint8_t local_team,
	                             CCSPlayerController*& out_ctrl,
	                             C_CSPlayerPawn*& out_pawn,
	                             int& out_ent_idx,
	                             Vector3D& out_approx )
	{
		if ( !base_ent )
			return false;
		__try {
			const CSchemaClassBinding* binding = base_ent->GetSchemaClassBinding( );
			if ( !binding || !binding->szName || std::strcmp( binding->szName, "CCSPlayerController" ) != 0 )
				return false;

			auto* ctrl = reinterpret_cast< CCSPlayerController* >( base_ent );
			if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
				return false;

			auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
			if ( !pawn || pawn == local_pawn || !pawn->IsEntityAlive( ) )
				return false;

			CGameSceneNode* node = pawn->GetSceneNode( );
			if ( !node || read_schema< bool >( node, "CGameSceneNode", "m_bDormant", false ) )
				return false;
			if ( !teammates && pawn->GetTeamNum( ) == local_team )
				return false;

			out_ctrl    = ctrl;
			out_pawn    = pawn;
			out_ent_idx = ctrl->GetPawnHandle( ).GetEntryIndex( );
			out_approx  = node->GetAbsOrigin( ) + Vector3D{ 0.f, 0.f, 45.f };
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
void f_aimbot::on_paint( ) { }

void f_aimbot::on_render( ImDrawList* list )
{
	if ( !list || g_ctx.m_unloading || !GET_VARIABLE( g_variables.m_aimbot_enable, bool ) || !GET_VARIABLE( g_variables.m_aimbot_draw_fov, bool ) )
		return;
	if ( !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) )
		return;

	const float fov = GET_VARIABLE( g_variables.m_aimbot_fov, float );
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

	// Refresh lag records for all active player pawns
	const auto entities    = Cache::GetEntitiesFromCache( );
	const uint8_t local_team = local_pawn->GetTeamNum( );

	struct CandidateEntity {
		CCSPlayerController* ctrl      = nullptr;
		C_CSPlayerPawn*      pawn      = nullptr;
		int                  ent_index = 0;
		float                fov_est   = 999.f;
		float                dist      = 0.f;
	};
	std::vector< CandidateEntity > candidates;
	candidates.reserve( 16 );

	const WeaponProps wp = query_weapon_props( Globals::ActiveWeapon );

	// Snapshot player records every tick when backtrack is active
	if ( GET_VARIABLE( g_variables.m_aimbot_backtrack, bool ) ) {
		for ( const auto& entry : entities ) {
			if ( !entry.pBaseEntity || entry.EntityIndex < 0 || entry.EntityIndex >= k_max_players )
				continue;
			CCSPlayerController* ctrl = nullptr;
			C_CSPlayerPawn* pawn      = nullptr;
			int ent_idx               = 0;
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

	Vector3D* base_view = cmd->GetViewAngles( );
	Vector3D* cam_view  = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	const bool silent   = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	Vector3D* active_view = ( !silent && cam_view ) ? cam_view : base_view;
	if ( !active_view )
		return;

	const Vector3D original_cam = cam_view ? *cam_view : *active_view;
	const Vector3D local_eye    = local_pawn->GetEyePosition( );
	const Vector3D punch        = get_aim_punch( local_pawn );
	const float rcs_scale       = GET_VARIABLE( g_variables.m_aimbot_rcs, bool ) ? GET_VARIABLE( g_variables.m_aimbot_rcs_scale, float ) : 0.f;
	const Vector3D cur_aim      = clamp_pitch_yaw( *active_view + punch * rcs_scale );

	// Check if previous target died -> enforce target switch cooldown
	if ( g_prev_target_pawn ) {
		bool alive = false;
		int hp     = 0;
		if ( seh_read_pawn_health( reinterpret_cast< C_CSPlayerPawn* >( g_prev_target_pawn ), alive, hp ) ) {
			if ( !alive && g_prev_target_hp > 0 ) {
				g_last_kill_time = std::chrono::steady_clock::now( );
				g_prev_target_hp = 0;
			}
		} else {
			g_prev_target_pawn = nullptr;
		}
	}

	const float max_fov      = GET_VARIABLE( g_variables.m_aimbot_fov, float );
	const bool teammates     = GET_VARIABLE( g_variables.m_aimbot_teammates, bool );
	const bool vis_check     = GET_VARIABLE( g_variables.m_aimbot_vis_check, bool );
	const bool allow_awall   = GET_VARIABLE( g_variables.m_aimbot_autowall, bool );
	const bool use_mp        = GET_VARIABLE( g_variables.m_aimbot_multipoint, bool );
	const float mp_scale     = GET_VARIABLE( g_variables.m_aimbot_multipoint_scale, float );
	const int min_dmg        = std::max( 0, GET_VARIABLE( g_variables.m_aimbot_min_damage, int ) );
	const float req_hc       = GET_VARIABLE( g_variables.m_aimbot_hitchance, float );
	const int target_mode    = GET_VARIABLE( g_variables.m_aimbot_target_mode, int );
	const bool use_bt        = GET_VARIABLE( g_variables.m_aimbot_backtrack, bool );
	const float bt_max_sec   = std::clamp( GET_VARIABLE( g_variables.m_aimbot_backtrack_ms, float ), 0.f, 200.f ) * 0.001f;
	const auto& enabled_hb   = GET_VARIABLE( g_variables.m_aimbot_hitboxes, std::vector< bool > );

	for ( const auto& entry : entities ) {
		CCSPlayerController* ctrl = nullptr;
		C_CSPlayerPawn* pawn      = nullptr;
		int ent_idx               = 0;
		Vector3D approx{ };
		if ( !seh_resolve_enemy_pawn( entry.pBaseEntity, local_ctrl, local_pawn, teammates, local_team, ctrl, pawn, ent_idx, approx ) )
			continue;

		const float d = local_eye.DistanceTo( approx );
		if ( d > wp.range + 64.f )
			continue;

		const float rough_fov = angle_fov( cur_aim, clamp_pitch_yaw( Math::CalculateAngle( local_eye, approx ) ) );
		if ( rough_fov > max_fov + 20.f )
			continue;

		CandidateEntity ce{ };
		ce.ctrl      = ctrl;
		ce.pawn      = pawn;
		ce.ent_index = ent_idx;
		ce.fov_est   = rough_fov;
		ce.dist      = d;
		candidates.push_back( ce );
	}

	std::sort( candidates.begin( ), candidates.end( ), [ & ]( const CandidateEntity& a, const CandidateEntity& b ) {
		if ( target_mode == 2 )
			return a.dist < b.dist;
		return a.fov_est < b.fov_est;
	} );

	struct BestTarget {
		bool            found      = false;
		C_CSPlayerPawn* pawn       = nullptr;
		int             ent_index  = 0;
		int             tick_count = 0;
		Vector3D        angle{ };
		Vector3D        point{ };
		HitboxCapsule   capsule{ };
		float           fov        = 999.f;
		float           damage     = 0.f;
		float           dist       = 99999.f;
	} best{ };
	best.fov = max_fov;

	const CGlobalVars* gv  = Interfaces::GlobalVars( );
	const float now_time   = gv ? gv->CurTime : 0.f;

	std::vector< HitboxCapsule > capsules;
	std::vector< Vector3D > scan_pts;

	for ( const auto& ce : candidates ) {
		// Enforce target switch delay if switching onto a different pawn right after a kill
		const int delay_ms = GET_VARIABLE( g_variables.m_aimbot_target_delay_ms, int );
		if ( delay_ms > 0 && ce.pawn != g_prev_target_pawn ) {
			const auto ms = std::chrono::duration_cast< std::chrono::milliseconds >(
								std::chrono::steady_clock::now( ) - g_last_kill_time )
								.count( );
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

	static Vector3D s_old_punch{ };
	if ( !best.found ) {
		// Standalone & spray-release RCS
		const bool rcs_on    = GET_VARIABLE( g_variables.m_aimbot_rcs, bool );
		const bool standalone = GET_VARIABLE( g_variables.m_aimbot_rcs_standalone, bool );
		const int rcs_start  = std::max( 1, GET_VARIABLE( g_variables.m_aimbot_rcs_start, int ) );
		const int shots      = local_pawn->GetShotsFired( );

		if ( rcs_on && ( cmd->IsHeld( IN_ATTACK ) || standalone ) && shots >= rcs_start ) {
			const Vector3D delta = ( punch - s_old_punch ) * rcs_scale;
			Vector3D rcs_a       = clamp_pitch_yaw( *active_view - delta );
			if ( !silent && Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( rcs_a );
			if ( base_view )
				*base_view = rcs_a;
		}
		s_old_punch = punch;
		g_humanizer.reset( );
		return;
	}
	s_old_punch = punch;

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

	// Optional auto-stop to minimize inaccuracy before firing
	if ( GET_VARIABLE( g_variables.m_aimbot_autostop, bool ) ) {
		const Vector3D vel = local_pawn->GetAbsVelocity( );
		if ( std::sqrtf( vel.x * vel.x + vel.y * vel.y ) > 15.f ) {
			cmd->SetMove( 0.f, 0.f );
		}
	}

	// Compute recoil-compensated aim target
	const Vector3D compensated = clamp_pitch_yaw( best.angle - punch * rcs_scale );

	// Apply smoothing / spring-damper humanizer (skipped in silent aim or instant mode)
	const float smooth_val = silent ? 1.f : GET_VARIABLE( g_variables.m_aimbot_smooth, float );
	const int smooth_mode  = silent ? 3 : GET_VARIABLE( g_variables.m_aimbot_smooth_mode, int );
	const float dt         = TICK_INTERVAL;

	Vector3D aim_step = apply_smoothing( *active_view, compensated, best.pawn, smooth_val, smooth_mode, dt );

	// Hitchance verification before committing nospread & autoshoot
	const bool hc_ok = check_hitchance( local_eye, best.angle, best.capsule, wp, req_hc );

	// Seed-convergent NoSpread applied on shooting / autoshoot tick
	const bool want_shoot = GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) && hc_ok;
	const bool firing     = cmd->IsHeld( IN_ATTACK ) || want_shoot;

	Vector3D final_cmd_ang = aim_step;
	if ( GET_VARIABLE( g_variables.m_aimbot_nospread, bool ) && firing ) {
		const int p_tick = static_cast< int >( local_ctrl->GetTickBase( ) );
		final_cmd_ang    = solve_nospread_angle( local_pawn, wp, aim_step, punch * rcs_scale, p_tick, cmd->Base( )->RandomSeed );
	}

	if ( !silent && Interfaces::pCSGOInput ) {
		Vector3D cam_write = clamp_pitch_yaw( final_cmd_ang );
		Interfaces::pCSGOInput->SetViewAngles( cam_write );
	}

	if ( base_view )
		*base_view = final_cmd_ang;

	write_input_history( cmd, final_cmd_ang, best.tick_count, best.ent_index );

	if ( silent || std::fabsf( normalize_yaw( final_cmd_ang.y - original_cam.y ) ) > 0.1f )
		apply_movement_fix( cmd, original_cam.y, final_cmd_ang.y );

	if ( want_shoot && Globals::ActiveWeapon ) {
		if ( Globals::ActiveWeapon->GetClip( ) > 0 &&
		     Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) ) ) {
			CmdButtons::PressButton( cmd, IN_ATTACK );
			if ( !CmdButtons::AddSubtickPress( cmd, IN_ATTACK ) )
				cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
		}
	}
}

void f_aimbot::on_event( void*, const char* ) { }

void f_aimbot::on_level_init( const char* )
{
	g_trigger_holding  = false;
	g_prev_target_pawn = nullptr;
	g_hc_cache.valid   = false;
	g_humanizer.reset( );
	for ( auto& ph : g_history ) {
		ph.pawn = nullptr;
		ph.head = 0;
		for ( auto& r : ph.records )
			r.valid = false;
	}
}

void f_aimbot::on_level_shutdown( )
{
	g_trigger_holding  = false;
	g_prev_target_pawn = nullptr;
	g_hc_cache.valid   = false;
	g_humanizer.reset( );
}
