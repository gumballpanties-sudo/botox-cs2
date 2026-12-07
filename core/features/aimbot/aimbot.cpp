#define NOMINMAX
#include "aimbot.h"
#include "grenade_aim.h"
#include "hit_chance.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../esp/esp.h"
#include "../hud/hud.h"
#include "../prediction/prediction.h"
#include "../prediction/run_command_trial.h"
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
#include <cstdint>
#include <cstring>
#include <vector>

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

	/* ---- velocity nospread ( shared.cpp get_spread_seed / calculate_spread / find_spread_correction, rage fire_gun ) ----
	   the server seeds spread from the input history view angles ( incl. roll ) + tick: solve an angle whose own seed cancels
	   its spread, roll turns the spread onto the pitch axis. sigs = velocity protection\patterns.cpp, re-scanned 12-06 build */
	using tick_view_seed_fn = std::uint32_t( __fastcall* )( void*, const Vector3D*, int );
	using calc_spread_fn    = void( __fastcall* )( std::int16_t, int, int, std::uint32_t, float, float, float, float*, float* );
	using get_spread_fn     = float( __fastcall* )( void* );
	using get_inacc_fn      = float( __fastcall* )( void*, float*, float* );
	using update_acc_fn     = void( __fastcall* )( void* );
	using aim_punch_fn      = void( __fastcall* )( void*, Vector3D*, std::uint32_t );

	struct ns_fns_t
	{
		tick_view_seed_fn seed = nullptr;
		calc_spread_fn calc    = nullptr;
		get_spread_fn spread   = nullptr;
		get_inacc_fn inacc     = nullptr;
		update_acc_fn update   = nullptr;
		aim_punch_fn punch     = nullptr;
	};

	const ns_fns_t& ns_fns( )
	{
		static ns_fns_t f = [ ] {
			ns_fns_t o;
			o.seed = reinterpret_cast< tick_view_seed_fn >( Utils::Memory::SignatureScan(
				"client.dll", "48 89 5C 24 08 57 48 81 EC F0 00 00 00 F3 0F 10 0A 48 8D 8C 24 10 01 00 00 41 8B D8 48 8B FA E8 ? ? ? ? F3 0F 10 4F 04" ) );
			if ( auto* call = Utils::Memory::SignatureScan( "client.dll", "28 F3 44 0F 11 44 24 20 E8 ? ? ? ? 48 8D 85 B0 00 00 00" ) )
				o.calc = reinterpret_cast< calc_spread_fn >( Utils::Memory::RelativeAddress( call + 8, 1, 5 ) );
			o.spread = reinterpret_cast< get_spread_fn >( Utils::Memory::SignatureScan(
				"client.dll", "48 63 91 ? ? ? ? 48 8B 81 ? ? ? ? 85 D2 78 ? 48 83 FA 02 73 ? F3 0F 10 84 90 50 07 00 00" ) );
			o.inacc = reinterpret_cast< get_inacc_fn >( Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24" ) );
			o.update = reinterpret_cast< update_acc_fn >( Utils::Memory::SignatureScan( "client.dll", "40 57 41 56 48 83 EC ? 48 8B F9 E8 ? ? ? ? 4C 8B F0 48 85 C0" ) );
			if ( auto* call = Utils::Memory::SignatureScan( "client.dll", "15 00 00 48 8D 54 24 20 E8 ? ? ? ? F3 0F 10 15" ) )
				o.punch = reinterpret_cast< aim_punch_fn >( Utils::Memory::RelativeAddress( call + 8, 1, 5 ) );

			// GetSpread hardcodes vdata +0x750 / weapon +0x1a40 ( f_view overlays rule )
			if ( SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_flSpread" ) != 0x750 || SchemaManager::GetOffset( "C_CSWeaponBase", "m_weaponMode" ) != 0x1a40 )
				o.spread = nullptr;
			MESSAGE_INFO( "[aimbot] nospread fns: seed %p calc %p spread %p inacc %p update %p punch %p", reinterpret_cast< void* >( o.seed ),
			              reinterpret_cast< void* >( o.calc ), reinterpret_cast< void* >( o.spread ), reinterpret_cast< void* >( o.inacc ),
			              reinterpret_cast< void* >( o.update ), reinterpret_cast< void* >( o.punch ) );
			return o;
		}( );
		return f;
	}

	struct ns_state_t
	{
		float inaccuracy   = 0.f;
		float spread       = 0.f;
		float recoil_index = 0.f;
		int def_idx        = 0;
		int num_bullets    = 1;
		int tick           = 0;
		Vector3D punch{ };
	};

	bool seh_seed( const ns_fns_t& f, const Vector3D& ang, const int tick, std::uint32_t& out )
	{
		__try {
			out = f.seed( nullptr, &ang, tick );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool seh_calc( const ns_fns_t& f, const ns_state_t& s, const int seed, float& x, float& y )
	{
		__try {
			x = y = 0.f;
			f.calc( static_cast< std::int16_t >( s.def_idx ), s.num_bullets, 0, static_cast< std::uint32_t >( seed + 1 ), s.inaccuracy, s.spread,
			        s.recoil_index, &x, &y );
			return std::isfinite( x ) && std::isfinite( y );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	// velocity get_spread + get_inaccuracy( true ): UpdateAccuracyPenalty then GetInaccuracy, accuracy block put back
	bool seh_accuracy( const ns_fns_t& f, void* weapon, std::uint8_t* block, const std::uint32_t size, float& spread, float& inaccuracy )
	{
		std::uint8_t backup[ 0x100 ];
		std::memcpy( backup, block, size );
		bool ok = true;
		__try {
			spread = f.spread( weapon );
			f.update( weapon );
			inaccuracy = f.inacc( weapon, nullptr, nullptr );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			ok = false;
		}
		std::memcpy( block, backup, size );
		return ok && std::isfinite( spread ) && std::isfinite( inaccuracy );
	}

	bool read_weapon_state( C_CSWeapon* weapon, ns_state_t& s )
	{
		const ns_fns_t& f = ns_fns( );
		if ( !weapon || !f.spread || !f.inacc || !f.update )
			return false;
		static const std::uint32_t begin  = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flTurningInaccuracyDelta" );
		static const std::uint32_t recoil = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flRecoilIndex" );
		if ( !begin || recoil < begin || recoil - begin + 4 > 0x100 )
			return false;
		auto* const base = reinterpret_cast< std::uint8_t* >( weapon );
		if ( !seh_accuracy( f, weapon, base + begin, recoil - begin + 4, s.spread, s.inaccuracy ) )
			return false;
		s.recoil_index = *reinterpret_cast< const float* >( base + recoil );
		return true;
	}

	void read_weapon_ids( C_CSWeapon* weapon, ns_state_t& s )
	{
		s.def_idx = reinterpret_cast< C_BaseEntity* >( weapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
		static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		static const std::uint32_t bullets  = SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_nNumBullets" );
		const auto vdata = subclass ? *reinterpret_cast< const std::uintptr_t* >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 ) : 0;
		if ( vdata && bullets )
			s.num_bullets = *reinterpret_cast< const int* >( vdata + bullets );
	}

	// server.dll ( RE 12-07 ): sv_usercmd_custom_random_seed on = the shot seed is a server random, this flag clears.
	// then no seed can be solved and a correction only moves the shot off the point
	bool seed_synced( CCSPlayerController* ctrl )
	{
		const bool synced = read_schema< bool >( ctrl, "CCSPlayerController", "m_bFireBulletsSeedSynchronized", true );
		static int last   = -1;
		if ( last != static_cast< int >( synced ) ) {
			last = synced;
			MESSAGE_INFO( "[aimbot] nospread: server seed %s", synced ? "synced, seed solve on" : "random (sv_usercmd_custom_random_seed), seed solve off, hit chance gates auto shoot" );
		}
		return synced;
	}

	// share of this tick's real cone ( game calculate_spread, seeds 1..64, current inaccuracy / spread / recoil index ) on any target hitbox,
	// -1 = unreadable ( never blocks the shot )
	constexpr int k_hc_samples = 64;

	float hit_chance( C_CSPlayerPawn* target, C_CSWeapon* weapon, const Vector3D& eye, const Vector3D& bullet, ns_state_t& s, int& boxes )
	{
		const ns_fns_t& f = ns_fns( );
		boxes             = 0;
		if ( !weapon || !f.calc || !read_weapon_state( weapon, s ) )
			return -1.f;
		read_weapon_ids( weapon, s );

		std::vector< n_esp::esp_hitbox_t > shapes;
		if ( !n_esp::hitbox_capsules( target, shapes ) )
			return -1.f;
		n_hit_chance::capsule caps[ 32 ];
		for ( const auto& b : shapes ) {
			if ( boxes == 32 )
				break;
			caps[ boxes++ ] = { { b.a.x, b.a.y, b.a.z }, { b.b.x, b.b.y, b.b.z }, b.radius };
		}

		float xs[ k_hc_samples ], ys[ k_hc_samples ];
		for ( int i = 0; i < k_hc_samples; ++i )
			if ( !seh_calc( f, s, i, xs[ i ], ys[ i ] ) )
				return -1.f;
		return n_hit_chance::share( caps, boxes, { eye.x, eye.y, eye.z }, bullet.x, bullet.y, xs, ys, k_hc_samples );
	}

	bool seh_engine_punch( const ns_fns_t& f, void* services, Vector3D& out )
	{
		__try {
			f.punch( services, &out, 0u );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	// velocity shared::find_spread_correction stages 1 + 2 under a hard time cap; its 20000 step spiral is dropped ( ~15% of
	// shots ran it to the end = 40k engine calls, the 12-06 lag ). No exact solution = stage 3: roll is hashed into the seed
	// but only turns the spread, so scan rolls at the aim angle and keep the smallest spread ( shot stays this tick ).
	// stage: 1 fixed point, 2 brute pitch, 3 least spread, 0 none ( fault ). all-zero = no solution
	constexpr auto k_ns_exact_budget = std::chrono::microseconds( 600 );
	constexpr auto k_ns_budget       = std::chrono::microseconds( 1000 );
	constexpr int k_ns_min_rolls     = 32;

	Vector3D find_spread_correction( const Vector3D& aim_angle, const ns_state_t& s, int& stage, float& miss_deg )
	{
		const ns_fns_t& f  = ns_fns( );
		const auto start   = std::chrono::steady_clock::now( );
		const auto until   = start + k_ns_exact_budget;
		bool fault         = false;
		stage              = 0;
		miss_deg           = 0.f;

		const auto seed_of = [ & ]( const Vector3D& a ) -> std::uint32_t {
			const Vector3D sent( a.x - s.punch.x, a.y - s.punch.y, a.z );
			std::uint32_t seed = 0;
			if ( !seh_seed( f, sent, s.tick, seed ) )
				fault = true;
			return seed;
		};
		const auto correct_for = [ & ]( const std::uint32_t seed ) {
			float x = 0.f, y = 0.f;
			if ( !seh_calc( f, s, static_cast< int >( seed ), x, y ) )
				fault = true;
			Vector3D adj = aim_angle;
			adj.x += std::atan( std::sqrt( x * x + y * y ) ) * k_deg;
			adj.z = -std::atan2( x, y ) * k_deg;
			return adj;
		};

		{
			std::uint32_t seed = seed_of( aim_angle );
			for ( int i = 0; i < 24 && !fault; ++i ) {
				const Vector3D adj           = correct_for( seed );
				const std::uint32_t adj_seed = seed_of( adj );
				if ( adj_seed == seed ) {
					stage = fault ? 0 : 1;
					return fault ? Vector3D{ } : adj;
				}
				seed = adj_seed;
			}
		}

		for ( int i = 0; i < 720 && !fault; i++ ) {
			if ( ( i & 15 ) == 0 && std::chrono::steady_clock::now( ) > until )
				break;
			const Vector3D test( static_cast< float >( i ) / 2.f, aim_angle.y, 0.f );
			const std::uint32_t seed = seed_of( test );
			const Vector3D adj       = correct_for( seed );
			if ( seed_of( adj ) == seed ) {
				stage = fault ? 0 : 2;
				return fault ? Vector3D{ } : adj;
			}
		}
		if ( fault )
			return { };

		const auto stop = start + k_ns_budget;
		Vector3D best{ };
		float best_m = -1.f;
		for ( int k = 0; k < k_ns_min_rolls || ( k & 7 ) != 0 || std::chrono::steady_clock::now( ) < stop; ++k ) {
			const Vector3D test( aim_angle.x, aim_angle.y, std::fmod( static_cast< float >( k ) * 7.31f, 360.f ) - 180.f );
			const std::uint32_t seed = seed_of( test );
			float x = 0.f, y = 0.f;
			if ( fault || !seh_calc( f, s, static_cast< int >( seed ), x, y ) )
				return { };
			const float m = x * x + y * y;
			if ( best_m < 0.f || m < best_m ) {
				best_m = m;
				best   = test;
			}
		}
		stage    = 3;
		miss_deg = std::atan( std::sqrt( best_m ) ) * k_deg;
		return best;
	}

	// aimbot -> solve hand-off for this cmd
	struct
	{
		std::uint32_t command = 0;
		bool valid            = false;
		bool autoshoot        = false;
	} g_ns;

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

	const float fov = g_draw_fov.load( ); // held weapon's class fov, set in create move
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
	if ( !local_pawn || !local_ctrl || !local_pawn->IsEntityAlive( ) ) {
		g_draw_fov.store( 0.f );
		release_lock( );
		g_silent.valid = false;
		g_aim_burst    = false;
		g_pass.valid   = false;
		g_rcs          = { };
		return;
	}

	n_grenade_aim::latch( cmd );
	run_triggerbot( local_pawn, local_ctrl, cmd );

	Vector3D* base_view = cmd->GetViewAngles( );

	if ( g_pass.valid && g_pass.command == cmd->CommandNumber ) {
		if ( g_pass.write ) {
			if ( g_pass.camera && Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( g_pass.angle );
			write_cmd_angles( cmd, base_view, g_pass.angle );
		}
		if ( g_pass.ns ) {
			g_ns.command   = cmd->CommandNumber;
			g_ns.valid     = true;
			g_ns.autoshoot = g_pass.fire;
		} else if ( g_pass.fire ) {
			cmd->SetButton( IN_ATTACK, true );
			cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
		}
		if ( g_pass.scope )
			cmd->SetButton( IN_SECOND_ATTACK, true );
		return;
	}

	g_pass         = { };
	g_pass.command = cmd->CommandNumber;
	g_pass.valid   = true;

	std::uint16_t weapon_def = 0;
	if ( Globals::ActiveWeapon )
		weapon_def = reinterpret_cast< C_BaseEntity* >( Globals::ActiveWeapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
	const bool enabled            = GET_VARIABLE( g_variables.m_aimbot_enable, bool );
	const aim_settings_t settings = weapon_settings( weapon_class( weapon_def ), local_pawn );
	g_draw_fov.store( enabled ? settings.fov : 0.f );

	const Vector3D punch = get_aim_punch( local_pawn );
	{
		const bool punch_up = std::fabs( punch.x ) + std::fabs( punch.y ) >= 0.02f;
		if ( weapon_def != g_rcs.weapon ) {
			g_rcs.weapon = weapon_def;
			g_rcs.shots  = 0;
			g_rcs.stale  = punch_up;
		}
		if ( !punch_up ) {
			g_rcs.shots = 0;
			g_rcs.stale = false;
			g_aim_burst = false;
		}
		const int game_shots = local_pawn->GetShotsFired( );
		if ( game_shots > g_rcs.last_game_shots )
			g_rcs.shots += game_shots - g_rcs.last_game_shots;
		g_rcs.last_game_shots = game_shots;
	}

	// csgo can_aimbot: aim on key = the key, else while firing ( r8 fires on attack2 too ). no ammo = no scan, lock kept
	const key_bind_t& key = GET_VARIABLE( g_variables.m_aimbot_key, key_bind_t );
	const bool on_key     = GET_VARIABLE( g_variables.m_aimbot_on_key, bool ) && key.m_key_style != 0;
	const bool firing     = cmd->IsHeld( IN_ATTACK ) || ( weapon_def == 64 && cmd->IsHeld( IN_SECOND_ATTACK ) );
	const bool allowed    = enabled && !g_menu.m_opened && ( on_key ? key_active( key ) : firing ) && settings.fov > 0.f && !is_non_gun( weapon_def );
	if ( !allowed )
		release_lock( );
	const bool has_ammo = !Globals::ActiveWeapon || Globals::ActiveWeapon->GetClip( ) > 0;

	Vector3D* cam_view    = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	const bool silent     = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	Vector3D* active_view = ( !silent && cam_view ) ? cam_view : base_view;
	if ( !active_view || !enabled ) {
		g_rcs.applied = { };
		return;
	}

	// csgo rcs_offset: punch * weapon_recoil_scale * rcs %, pitch / yaw split, from the start bullet on
	const auto rcs_want = [ & ]( const float strength ) -> Vector3D {
		if ( strength <= 0.f || g_rcs.stale || g_rcs.shots < GET_VARIABLE( g_variables.m_aimbot_rcs_start, int ) )
			return { };
		const float k = k_recoil_scale * strength / 100.f;
		return { punch.x * k * GET_VARIABLE( g_variables.m_aimbot_rcs_pitch, float ) / 100.f, punch.y * k * GET_VARIABLE( g_variables.m_aimbot_rcs_yaw, float ) / 100.f, 0.f };
	};

	const Vector3D local_eye = Prediction::ShootPosition( cmd );
	// fov from where the bullet goes: silent = view + full punch, visible = camera + comp already baked into it
	const Vector3D cur_aim = normalize_angles( *active_view + ( silent ? punch * k_recoil_scale : g_rcs.applied ) );

	const bool teammates     = GET_VARIABLE( g_variables.m_aimbot_teammates, bool );
	const bool vis_check     = GET_VARIABLE( g_variables.m_aimbot_vis_check, bool );
	const bool autowall      = GET_VARIABLE( g_variables.m_aimbot_autowall, bool );
	const float min_damage   = static_cast< float >( GET_VARIABLE( g_variables.m_aimbot_min_damage, int ) );
	const bool no_switch     = GET_VARIABLE( g_variables.m_aimbot_no_switch, bool );
	const uint8_t local_team = local_pawn->GetTeamNum( );
	void* const locked       = g_lock.load( );

	// csgo scan: sniper unscoped = body only, else the menu boxes; "bodyshot if lethal" adds body points taken only on a kill
	std::uint32_t points = 0;
	if ( settings.sniper && !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) )
		points = k_body_points;
	else
		for ( int p = 0; p < k_points; ++p )
			if ( settings.groups & ( 1u << k_point_group[ p ] ) )
				points |= 1u << p;
	const std::uint32_t lethal_only = settings.lethal ? k_body_points & ~points : 0u;
	points |= lethal_only;

	float best_fov            = settings.fov;
	Vector3D best_angle       = { };
	C_CSPlayerPawn* best_pawn = nullptr;
	bool locked_seen = false, locked_dead = false;

	const bool scan     = allowed && has_ammo && GetTickCount64( ) >= g_switch_block.load( );
	const auto entities = Cache::GetEntitiesFromCache( );
	for ( const auto& entry : entities ) {
		if ( !scan && !locked )
			break;
		if ( !entry.pBaseEntity )
			continue;
		const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding( );
		if ( !binding || !binding->szName || std::strcmp( binding->szName, "CCSPlayerController" ) != 0 )
			continue;

		auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
		if ( ctrl == local_ctrl || !ctrl->GetPawnHandle( ).IsValid( ) )
			continue;

		auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( ctrl->GetPawnHandle( ) ) );
		if ( !pawn || pawn == local_pawn )
			continue;
		if ( pawn->GetHealth( ) <= 0 ) {
			locked_dead |= pawn == locked;
			continue;
		}
		if ( read_schema< bool >( pawn->GetSceneNode( ), "CGameSceneNode", "m_bDormant", false ) )
			continue;
		if ( !teammates && pawn->GetTeamNum( ) == local_team )
			continue;
		locked_seen |= pawn == locked;
		if ( !scan || ( no_switch && locked && pawn != locked ) )
			continue;

		Vector3D centers[ k_points ]{ };
		const std::uint32_t have = n_esp::hitbox_centers( pawn, k_point_names, k_points, centers );
		const float health       = static_cast< float >( pawn->GetHealth( ) );
		const int target_index   = ctrl->GetPawnHandle( ).GetEntryIndex( );

		for ( int p = 0; p < k_points; ++p ) {
			if ( !( points & ( 1u << p ) ) )
				continue;
			Vector3D pos{ };
			if ( have & ( 1u << p ) )
				pos = centers[ p ];
			else if ( !safe_bone_pos( pawn, k_point_bones[ p ], pos ) )
				continue;

			const Vector3D ang = normalize_angles( Math::CalculateAngle( local_eye, pos ) );
			const float fov    = angle_fov( cur_aim, ang );
			if ( !std::isfinite( fov ) || fov >= best_fov )
				continue;

			// botox csgo passes_gate: seen, else autowall + min damage through the wall. lethal-only body = the hit kills
			const bool lethal = ( lethal_only & ( 1u << p ) ) != 0;
			float damage      = -1.f;
			const auto hit    = [ & ] {
				if ( damage < 0.f )
					damage = scale_damage( pawn, k_point_group[ p ], n_esp::wall_damage( local_pawn, local_eye, pos, target_index ) );
				return damage;
			};
			if ( vis_check && !is_visible( local_pawn, pawn, local_eye, pos ) && ( !autowall || hit( ) <= 0.f || hit( ) < min_damage ) )
				continue;
			if ( lethal && hit( ) < health )
				continue;

			best_fov   = fov;
			best_angle = ang;
			best_pawn  = pawn;
		}
	}

	// lock: freed when aim is off or it stops being a target; seen dead = short block until player_death sets the real delay
	if ( locked && !locked_seen ) {
		if ( locked_dead )
			block_switch( ( std::min )( k_lock_death_wait, switch_delay_ms( ) ) );
		release_lock( );
	}
	if ( best_pawn ) {
		if ( g_lock.load( ) != best_pawn )
			release_lock( );
		g_lock.store( best_pawn );
	} else if ( !no_switch )
		release_lock( );

	if ( !best_pawn ) {
		g_silent.valid = false;
		// standalone rcs ( csgo, every cmd ): "rcs only with aimbot" = only in a spray the aimbot aimed in
		const bool gated   = GET_VARIABLE( g_variables.m_aimbot_rcs_only_with_aimbot, bool ) && !g_aim_burst;
		const Vector3D want = rcs_want( gated ? 0.f : settings.rcs );
		if ( silent ) {
			// silent: the shot carries the comp, camera untouched
			g_rcs.applied = { };
			if ( want.x != 0.f || want.y != 0.f ) {
				g_pass.write = true;
				g_pass.angle = normalize_angles( *base_view - want );
				write_cmd_angles( cmd, base_view, g_pass.angle );
			}
			return;
		}
		// visible: comp baked into the camera, unwound as the punch decays
		const Vector3D next( rcs_unwind( g_rcs.applied.x, want.x, k_tick ), rcs_unwind( g_rcs.applied.y, want.y, k_tick ), 0.f );
		const Vector3D delta = next - g_rcs.applied;
		g_rcs.applied        = next;
		if ( std::fabs( delta.x ) > 1e-4f || std::fabs( delta.y ) > 1e-4f ) {
			g_pass.write  = true;
			g_pass.camera = true;
			g_pass.angle  = normalize_angles( *active_view - delta );
			if ( Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( g_pass.angle );
			write_cmd_angles( cmd, base_view, g_pass.angle );
		}
		return;
	}
	g_aim_burst = true;

	if ( GET_VARIABLE( g_variables.m_aimbot_autoscope, bool ) && is_sniper( weapon_def ) &&
	     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
		cmd->SetButton( IN_SECOND_ATTACK, true );
		g_pass.scope = true;
		return;
	}

	Vector3D final_ang{ };
	bool on_aim = true;
	if ( silent ) {
		// csgo silent: full comp so the bullet lands on the point, no smooth, the step limits the turn ( never the comp )
		const Vector3D comp  = punch * k_recoil_scale;
		const Vector3D input = *active_view;
		Vector3D from        = normalize_angles( input + comp );
		if ( g_silent.valid && g_silent.target == best_pawn && g_silent.command + 1 == cmd->CommandNumber )
			from = normalize_angles( g_silent.aim + Vector3D( input.x - g_silent.input.x, normalize_yaw( input.y - g_silent.input.y ), 0.f ) );
		Vector3D result  = best_angle;
		const float step = GET_VARIABLE( g_variables.m_aimbot_silent_step, float );
		if ( step > 0.f ) {
			const float want_p = result.x - from.x, want_y = normalize_yaw( result.y - from.y );
			const float dp = std::clamp( want_p, -step, step ), dy = std::clamp( want_y, -step, step );
			on_aim = dp == want_p && dy == want_y;
			result = normalize_angles( Vector3D( from.x + dp, from.y + dy, 0.f ) );
		}
		g_silent      = { best_pawn, cmd->CommandNumber, input, from, result, true };
		g_rcs.applied = { };
		final_ang     = normalize_angles( result - comp );
	} else {
		// csgo visible: smooth in no-recoil space ( camera + its comp ), comp put back unsmoothed ( a smoothed comp = spray climbs )
		g_silent.valid      = false;
		const Vector3D want = rcs_want( settings.rcs );
		const Vector3D comp( rcs_unwind( g_rcs.applied.x, want.x, k_tick ), rcs_unwind( g_rcs.applied.y, want.y, k_tick ), 0.f );
		const Vector3D from = normalize_angles( *active_view + g_rcs.applied );
		const float smooth  = ( std::max )( settings.smooth, 1.f );
		Vector3D result( from.x + ( best_angle.x - from.x ) / smooth, from.y + normalize_yaw( best_angle.y - from.y ) / smooth, 0.f );
		g_rcs.applied = comp;
		final_ang     = normalize_angles( result - comp );
		if ( Interfaces::pCSGOInput )
			Interfaces::pCSGOInput->SetViewAngles( final_ang );
	}

	g_pass.write  = true;
	g_pass.camera = !silent;
	g_pass.angle  = final_ang;
	write_cmd_angles( cmd, base_view, final_ang );

	// silent step short of the point = no auto shot yet ( csgo commits the shot only on aim )
	bool fire = false;
	if ( GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) && Globals::ActiveWeapon && on_aim ) {
		fire = Globals::ActiveWeapon->GetClip( ) > 0 &&
		       Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) );
	}

	// a live seed solve lands the shot itself; otherwise wait until enough of the cone covers the target ( bullet = sent view + full punch )
	const bool ns_live = GET_VARIABLE( g_variables.m_aimbot_nospread, bool ) && seed_synced( local_ctrl );
	if ( fire && !ns_live && settings.hitchance > 0.f ) {
		ns_state_t s;
		int boxes      = 0;
		const float hc = hit_chance( best_pawn, Globals::ActiveWeapon, local_eye, normalize_angles( final_ang + punch * k_recoil_scale ), s, boxes );
		const bool hold = hc >= 0.f && hc * 100.f < settings.hitchance;
		fire            = !hold;

		static std::uint32_t held = 0, fired = 0, unknown = 0;
		++( hc < 0.f ? unknown : hold ? held : fired );
		const std::uint32_t all = held + fired + unknown;
		if ( all <= 8 || all % 128 == 0 || ( hc < 0.f && unknown <= 4 ) )
			MESSAGE_INFO( "[aimbot] hit chance %.0f%% need %.0f%% -> %s (held %u fired %u unknown %u) inacc %.5f spread %.5f boxes %d", hc * 100.f,
			              settings.hitchance, hc < 0.f ? "UNKNOWN fire" : hold ? "hold" : "fire", held, fired, unknown, s.inaccuracy, s.spread, boxes );
	}
	g_pass.fire = fire;

	// nospread: n_nospread::solve presses this same cmd, solved or not
	if ( ns_live ) {
		g_pass.ns      = true;
		g_ns.command   = cmd->CommandNumber;
		g_ns.valid     = true;
		g_ns.autoshoot = fire;
	} else if ( fire ) {
		cmd->SetButton( IN_ATTACK, true );
		cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}
}

void n_nospread::solve( CUserCmd* cmd )
{
	if ( !cmd || !cmd->Base( ) || !g_ns.valid || g_ns.command != cmd->CommandNumber )
		return;
	const bool autoshoot = g_ns.autoshoot;
	g_ns                 = { };
	if ( !autoshoot && !cmd->IsHeld( IN_ATTACK ) )
		return;
	// the shot never waits on the solve ( instant aimbot ), a failed solve fires uncorrected
	const auto press = [ & ] {
		if ( autoshoot ) {
			cmd->SetButton( IN_ATTACK, true );
			cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
		}
	};

	C_CSPlayerPawn* const pawn      = Globals::LocalPlayerPawn;
	CCSPlayerController* const ctrl = Globals::LocalPlayerController;
	C_CSWeapon* const weapon        = Globals::ActiveWeapon;
	Vector3D* const base_view       = cmd->GetViewAngles( );
	const ns_fns_t& f               = ns_fns( );
	if ( !pawn || !ctrl || !weapon || !base_view || !f.seed || !f.calc )
		return press( );

	ns_state_t s;
	s.tick = static_cast< int >( ctrl->GetTickBase( ) );
	read_weapon_ids( weapon, s );

	s.punch = get_aim_punch( pawn );
	if ( f.punch ) {
		if ( void* svc = read_schema< void* >( pawn, "C_CSPlayerPawn", "m_pAimPunchServices" ) ) {
			Vector3D engine{ };
			if ( seh_engine_punch( f, svc, engine ) && std::isfinite( engine.x ) && std::isfinite( engine.y ) )
				s.punch = engine;
		}
	}

	// the bullet line the aimbot sent ( view + punch ), spread cancelled around it
	const Vector3D aim( base_view->x + s.punch.x, base_view->y + s.punch.y, 0.f );

	// later CreateMove passes of one cmd: same aim + tick = same answer, no second trial / search
	static struct
	{
		std::uint32_t command = 0;
		int tick              = 0;
		Vector3D aim{ }, adj{ };
		bool valid = false;
	} s_last;
	Vector3D adj{ };
	if ( s_last.valid && s_last.command == cmd->CommandNumber && s_last.tick == s.tick && s_last.aim.x == aim.x && s_last.aim.y == aim.y ) {
		adj = s_last.adj;
	} else {
		// velocity build_context: spread / inaccuracy / recoil index after this cmd's movement ( one movement-only trial tick,
		// weapon block restored by the trial ), else the current state
		bool trial = false, got = false;
		const auto t0 = std::chrono::steady_clock::now( );
		if ( RunCommandTrial::Ready( ) && !RunCommandTrial::Running( ) && RunCommandTrial::CommandStart( ctrl, pawn, cmd, [ ] { } ) ) {
			std::vector< CUserCmd* > before;
			if ( RunCommandTrial::Unpredicted( ctrl, pawn, cmd, before ) )
				trial = RunCommandTrial::Run( ctrl, pawn, cmd, before, 1, [ & ]( int ) {
					got = read_weapon_state( weapon, s );
					return true;
				} ) == 1 && got;
		}
		if ( !got && !read_weapon_state( weapon, s ) ) {
			static int told = 0;
			if ( told++ < 4 )
				MESSAGE_ERROR( "[aimbot] nospread: weapon accuracy unreadable, shot left uncorrected" );
			return press( );
		}
		const auto t1 = std::chrono::steady_clock::now( );

		int stage      = 0;
		float miss_deg = 0.f;
		adj            = find_spread_correction( aim, s, stage, miss_deg );
		const auto t2  = std::chrono::steady_clock::now( );
		s_last         = { cmd->CommandNumber, s.tick, aim, adj, true };

		static std::uint32_t by_stage[ 4 ]{ };
		++by_stage[ stage ];
		const std::uint32_t all = by_stage[ 0 ] + by_stage[ 1 ] + by_stage[ 2 ] + by_stage[ 3 ];
		const auto us           = [ ]( auto d ) { return static_cast< int >( std::chrono::duration_cast< std::chrono::microseconds >( d ).count( ) ); };
		if ( all <= 8 || all % 128 == 0 || ( stage != 1 && stage != 2 && by_stage[ stage ] <= 32 ) )
			MESSAGE_INFO( "[aimbot] nospread: %s stage %d (fixed %u brute %u least %u none %u) trial %d %dus search %dus miss %.4fdeg inacc %.5f spread %.5f recoil %.2f tick %d roll %.2f",
			              stage == 3 ? "least spread" : stage ? "solved" : "NO SOLUTION", stage, by_stage[ 1 ], by_stage[ 2 ], by_stage[ 3 ], by_stage[ 0 ],
			              trial ? 1 : 0, us( t1 - t0 ), us( t2 - t1 ), miss_deg, s.inaccuracy, s.spread, s.recoil_index, s.tick, adj.z );
	}
	if ( adj.x == 0.f && adj.y == 0.f && adj.z == 0.f )
		return press( );

	// fire_gun: history = ( aim - punch ) with roll, base cmd angle without roll
	const Vector3D sent( adj.x - s.punch.x, normalize_yaw( adj.y - s.punch.y ), adj.z );
	*base_view = Vector3D( sent.x, sent.y, 0.f );
	if ( cmd->CSGOUserCmd.InputHistoryEntry.pRep ) {
		for ( int i = 0; i < cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize; ++i ) {
			if ( auto* hist = cmd->CSGOUserCmd.InputHistoryEntry.pRep->tElements[ i ]; hist && hist->ViewAngles ) {
				hist->ViewAngles->Angle = sent;
				// CMsgQAngle has bits ( +0x10 ): x 1 | y 2 | z 4, roll must be sent
				*reinterpret_cast< std::uint32_t* >( reinterpret_cast< std::uint8_t* >( hist->ViewAngles ) + 0x10 ) |= 7u;
				hist->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
		}
	}
	press( );
}

// csgo on_player_death: frees the lock, own kill = switch delay
void f_aimbot::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name || std::strcmp( name, "player_death" ) )
		return;
	C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
	C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
	if ( !victim )
		return;
	// own kill of the lock ( or the lock freed < 1 s ago, death seen before the event ) = switch delay; other kills don't block
	bool was_lock = g_lock.load( ) == victim;
	if ( was_lock )
		release_lock( );
	else
		was_lock = g_recent.load( ) == victim && GetTickCount64( ) < g_recent_until.load( );
	if ( was_lock && attacker && attacker != victim && attacker == reinterpret_cast< C_BaseEntity* >( Globals::LocalPlayerPawn ) )
		block_switch( switch_delay_ms( ) );
}

static void reset_aim_state( )
{
	g_trigger_holding = false;
	g_lock.store( nullptr );
	g_recent.store( nullptr );
	g_switch_block.store( 0 );
	g_silent.valid = false;
	g_aim_burst    = false;
	g_pass.valid   = false;
	g_rcs          = { };
	n_grenade_aim::reset( );
}

void f_aimbot::on_level_init( const char* ) { reset_aim_state( ); }
void f_aimbot::on_level_shutdown( ) { reset_aim_state( ); }
