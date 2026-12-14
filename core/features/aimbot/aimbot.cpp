#define NOMINMAX
#include "aimbot.h"
#include "aim_step.h"
#include "grenade_aim.h"
#include "nospread_solve.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../esp/esp.h"
#include "../prediction/prediction.h"
#include "../view/view.h"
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
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>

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

	// first thing a bullet along ang hits ( spread ignored ), null on miss / fault
	decltype( CGameTrace{ }.Entity ) trace_shot( C_CSPlayerPawn* local_pawn, const Vector3D& start, const Vector3D& ang )
	{
		Vector3D fwd{ };
		angle_vectors( normalize_angles( ang ), fwd );
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( TraceManager::TraceShape( start, start + fwd * 8192.f, &ray, &filter, &trace ) )
				return trace.Entity;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return nullptr;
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

	template< typename F >
	bool seh_punch( F fn, void* svc, Vector3D& out )
	{
		__try {
			fn( svc, &out, false );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	Vector3D get_aim_punch( C_CSPlayerPawn* pawn )
	{
		if ( !pawn )
			return { };

		if ( void* svc = read_schema< void* >( pawn, "C_CSPlayerPawn", "m_pAimPunchServices" ) ) {
			// Mori: native eval adds decay + interp, base angles alone go stale between taps; flag true doubles, raw kept for rcs scale
			using fn_punch_t     = Vector3D*( __fastcall* )( void*, Vector3D*, bool );
			static auto fn_punch = reinterpret_cast< fn_punch_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 8B C4 48 89 58 10 48 89 68 18 48 89 70 20 57 48 83 EC 70 48 8B EA 41 0F B6 F0 48 8D 50 08" ) );
			static const bool layout_ok = SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_predictableBaseTick" ) == 0x48 &&
			                              SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" ) == 0x50 &&
			                              SchemaManager::GetOffset( "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" ) == 0xa4;
			Vector3D v{ };
			if ( fn_punch && layout_ok && seh_punch( fn_punch, svc, v ) && std::isfinite( v.x ) && std::isfinite( v.y ) && std::abs( v.x ) < 90.f &&
			     std::abs( v.y ) < 90.f )
				return Vector3D( v.x, v.y, 0.f );
			const Vector3D pred   = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_predictableBaseAngle" );
			const Vector3D unpred = read_schema< Vector3D >( svc, "CCSPlayer_AimPunchServices", "m_unpredictableBaseAngle" );
			return pred + unpred;
		}
		return read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_aimPunchAngle" );
	}

	/* ---- nospread: Mori CAim nospread.cpp 1:1 ( native seed + single bullet spread, inverse written into the firing history entry ) ---- */

	// Mori RandomScope: calc spread uses tier0's shared uniform stream, borrow it under the game's own mutex and put every byte back
	class random_scope_t {
		using acquire_t = void ( * )( void*, unsigned );
		using wake_t    = void( WINAPI* )( void* );
		struct adapter_t {
			std::byte* stream = nullptr;
			acquire_t acquire = nullptr;
			wake_t wake       = nullptr;
			adapter_t( )
			{
				const HMODULE module = GetModuleHandleW( L"tier0.dll" );
				auto* random         = reinterpret_cast< const unsigned char* >( GetProcAddress( module, "RandomFloat" ) );
				auto* seed           = reinterpret_cast< const unsigned char* >( GetProcAddress( module, "RandomSeed" ) );
				acquire              = reinterpret_cast< acquire_t >( GetProcAddress( module, "?AcquireLock@CAtomicMutex@@AEAAXI@Z" ) );
				wake                 = reinterpret_cast< wake_t >( GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), "WakeByAddressSingle" ) );
				const unsigned char prefix[] = { 0x48, 0x83, 0xec, 0x58, 0x0f, 0x29, 0x74, 0x24, 0x40 };
				if ( !random || !seed || !acquire || !wake || std::memcmp( random, prefix, sizeof( prefix ) ) || std::memcmp( random + 0x6e, "\x48\x8d\x0d", 3 ) ||
				     std::memcmp( seed + 0x74, "\x89\x05", 2 ) )
					return;
				std::int32_t offset = 0, seed_offset = 0;
				std::memcpy( &offset, random + 0x71, 4 );
				std::memcpy( &seed_offset, seed + 0x76, 4 );
				auto* candidate = const_cast< unsigned char* >( random + 0x75 + offset );
				if ( candidate != seed + 0x7a + seed_offset )
					return;
				MEMORY_BASIC_INFORMATION memory{ };
				if ( !VirtualQuery( candidate, &memory, sizeof( memory ) ) || memory.State != MEM_COMMIT || ( memory.Protect & ( PAGE_GUARD | PAGE_NOACCESS ) ) ||
				     ( memory.Protect & 0xff ) != PAGE_READWRITE || candidate + 0x94 > static_cast< unsigned char* >( memory.BaseAddress ) + memory.RegionSize )
					return;
				stream = reinterpret_cast< std::byte* >( candidate );
			}
		};
		static adapter_t& adapter( )
		{
			static adapter_t value;
			return value;
		}
		std::byte* stream = nullptr;
		std::array< std::byte, 0x88 > backup{ };

	public:
		random_scope_t( )
		{
			auto& a = adapter( );
			if ( !a.stream )
				return;
			stream               = a.stream;
			auto* mutex          = stream + 0x88;
			const unsigned thread = GetCurrentThreadId( );
			auto& owner          = *reinterpret_cast< volatile unsigned* >( mutex + 8 );
			auto& depth          = *reinterpret_cast< unsigned short* >( mutex + 4 );
			if ( owner == thread )
				++depth;
			else
				a.acquire( mutex, thread );
			std::memcpy( backup.data( ), stream, backup.size( ) );
		}
		~random_scope_t( )
		{
			if ( !stream )
				return;
			std::memcpy( stream, backup.data( ), backup.size( ) );
			auto* mutex = stream + 0x88;
			auto& depth = *reinterpret_cast< unsigned short* >( mutex + 4 );
			if ( --depth )
				return;
			*reinterpret_cast< volatile unsigned* >( mutex + 8 ) = 0;
			if ( InterlockedExchangeAdd( reinterpret_cast< volatile LONG* >( mutex ), -3 ) != 3 )
				adapter( ).wake( mutex );
		}
		explicit operator bool( ) const { return stream != nullptr; }
		random_scope_t( const random_scope_t& )            = delete;
		random_scope_t& operator=( const random_scope_t& ) = delete;
	};

	using ns_seed_t  = std::uint32_t ( * )( void*, const Vector3D*, int );
	using ns_inacc_t = float ( * )( void*, float*, float* );
	using ns_calc_t  = void ( * )( std::int16_t, int, int, std::uint32_t, float, float, float, float*, float* );

	struct ns_fns_t {
		ns_seed_t seed   = nullptr;
		ns_inacc_t inacc = nullptr;
		ns_calc_t calc   = nullptr;
		ns_fns_t( )
		{
			const auto s = Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 08 57 48 81 EC F0 00 00 00 F3 0F 10 0A 48 8D 8C 24 10 01 00 00 41 8B D8 48 8B FA" );
			const auto i = Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24" );
			const auto c = Utils::Memory::SignatureScan( "client.dll", "48 8B C4 48 89 58 18 48 89 68 20 89 50 10 56 57 41 54 41 56 41 57 48 81 EC E0 00 00 00" );
			if ( s && i && c ) {
				seed  = reinterpret_cast< ns_seed_t >( s );
				inacc = reinterpret_cast< ns_inacc_t >( i );
				calc  = reinterpret_cast< ns_calc_t >( c );
			}
			MESSAGE_INFO( "[nospread] seed %p inaccuracy %p calc spread %p, rng scope %s", reinterpret_cast< void* >( s ), reinterpret_cast< void* >( i ),
			              reinterpret_cast< void* >( c ), random_scope_t( ) ? "ready" : "unavailable" );
		}
	};
	const ns_fns_t& ns_fns( )
	{
		static const ns_fns_t value;
		return value;
	}

	bool seh_ns_seed( ns_seed_t fn, const Vector3D& ang, int tick, std::uint32_t& out )
	{
		__try {
			out = fn( nullptr, &ang, tick );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}
	bool seh_ns_calc( ns_calc_t fn, std::int16_t def, int mode, std::uint32_t seed, float inacc, float spread, float recoil, float* x, float* y )
	{
		__try {
			fn( def, 1, mode, seed, inacc, spread, recoil, x, y );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}
	bool seh_ns_inacc( ns_inacc_t fn, void* weapon, float& out )
	{
		__try {
			out = fn( weapon, nullptr, nullptr );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	CSGOInputHistoryEntryPB* history_entry( CUserCmd* cmd, const int index )
	{
		auto& hist = cmd->CSGOUserCmd.InputHistoryEntry;
		return hist.pRep && index >= 0 && index < hist.nCurrentSize ? hist.pRep->tElements[ index ] : nullptr;
	}

	// Mori firing_sample: held auto fire has no fresh press index, anchor the newest sample
	int firing_sample( CUserCmd* cmd, const bool automatic )
	{
		const int last    = cmd->CSGOUserCmd.InputHistoryEntry.pRep ? cmd->CSGOUserCmd.InputHistoryEntry.nCurrentSize - 1 : -1;
		const int start   = cmd->CSGOUserCmd.Attack1StartHistoryIndex;
		const bool pressed = ( cmd->ButtonState.ValueChanged & IN_ATTACK ) != 0;
		return !automatic && pressed && start >= 0 && start <= last ? start : last;
	}

	enum class ns_fail_t { bindings, weapon, history, time, ready, accuracy, rng, solution, angle, seed, count };
	unsigned g_ns_fails[ static_cast< int >( ns_fail_t::count ) ]{ };
	unsigned g_ns_corrected = 0;

	struct ns_fix_t {
		int index = -1;
		n_nospread::Shot shot{ };
		int tick           = 0;
		std::uint32_t seed = 0;
	};

	std::optional< ns_fix_t > ns_reject( const ns_fail_t reason, const int tick, const float fraction )
	{
		if ( ++g_ns_fails[ static_cast< int >( reason ) ] <= 2 )
			MESSAGE_INFO( "[nospread] correction rejected: reason=%d sample_tick=%d fraction=%.6f", static_cast< int >( reason ), tick, fraction );
		return std::nullopt;
	}

	float convar_float( const char* name, const float fallback )
	{
		const std::string s = n_view::convar_string( name );
		char* end           = nullptr;
		const float v       = std::strtof( s.c_str( ), &end );
		return end != s.c_str( ) && std::isfinite( v ) ? v : fallback;
	}

	// view = sent angle ( pitch, yaw ), punch = raw GetAngle value; automatic = our autoshoot press
	std::optional< ns_fix_t > ns_prepare( CUserCmd* cmd, C_CSWeapon* weapon, const std::uint16_t definition, const Vector3D& view, const Vector3D& raw_punch,
	                                      const bool automatic )
	{
		const auto& fns = ns_fns( );
		if ( !fns.seed || !fns.inacc || !fns.calc || !weapon || !std::isfinite( view.x ) || !std::isfinite( view.y ) )
			return ns_reject( ns_fail_t::bindings, 0, 0.f );

		// shotgun pellets can't share one inverse, r8 alt fire isn't the basic distribution
		const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		void* data                   = subclass ? *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 ) : nullptr;
		const std::uint32_t spread_off = SchemaManager::GetOffset( "CCSWeaponBaseVData", "m_flSpread" );
		const int bullets              = read_schema< int >( data, "CCSWeaponBaseVData", "m_nNumBullets", 0 );
		const int mode                 = read_schema< int >( weapon, "C_CSWeaponBase", "m_weaponMode", -1 );
		const float recoil             = read_schema< float >( weapon, "C_CSWeaponBase", "m_flRecoilIndex", NAN );
		if ( !data || !spread_off || bullets != 1 || definition == 64 || mode < 0 || mode > 1 || !std::isfinite( recoil ) )
			return ns_reject( ns_fail_t::weapon, 0, 0.f );

		const int index = firing_sample( cmd, automatic );
		auto* entry     = history_entry( cmd, index );
		if ( !entry )
			return ns_reject( ns_fail_t::history, 0, 0.f );
		const int tick       = entry->PlayerTickCount;
		const float fraction = entry->PlayerTickFraction;
		if ( !entry->ViewAngles || !( entry->HasBits & INPUT_HISTORY_BITS_VIEWANGLES ) || !( entry->HasBits & INPUT_HISTORY_BITS_PLAYER_TICK_COUNT ) || tick <= 0 ||
		     !std::isfinite( fraction ) || fraction < 0.f || fraction >= 1.f )
			return ns_reject( ns_fail_t::time, tick, fraction );
		// Mori manual_ready: the sample must be at / past the next attack time ( our press is gated before this )
		if ( !automatic && ( weapon->GetClip( ) <= 0 || tick < weapon->GetNextPrimaryAttackTick( ) ) )
			return ns_reject( ns_fail_t::ready, tick, fraction );

		// GetInaccuracy updates the accuracy block ( overlays.cpp ): keep it as it was
		const std::uint32_t begin = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flTurningInaccuracyDelta" );
		const std::uint32_t end   = SchemaManager::GetOffset( "C_CSWeaponBase", "m_flRecoilIndex" );
		if ( !begin || end < begin || end - begin + 4 > 0x100 )
			return ns_reject( ns_fail_t::accuracy, tick, fraction );
		std::uint8_t block_backup[ 0x100 ]{ };
		auto* const block = reinterpret_cast< std::uint8_t* >( weapon ) + begin;
		std::memcpy( block_backup, block, end - begin + 4 );
		float inaccuracy = NAN;
		const bool inacc_ok = seh_ns_inacc( fns.inacc, weapon, inaccuracy );
		std::memcpy( block, block_backup, end - begin + 4 );

		float spread = *reinterpret_cast< const float* >( reinterpret_cast< std::uintptr_t >( data ) + spread_off + 4 * mode );
		const std::string ns_cvar = n_view::convar_string( "weapon_accuracy_nospread" );
		if ( ns_cvar == "1" || ns_cvar == "true" )
			spread = 0.f;
		if ( !inacc_ok || !std::isfinite( inaccuracy ) || inaccuracy < 0.f || inaccuracy > 1.f || !std::isfinite( spread ) || spread < 0.f || spread > 1.f )
			return ns_reject( ns_fail_t::accuracy, tick, fraction );

		const float scale  = std::clamp( convar_float( "weapon_recoil_scale", 2.f ), 0.f, 10.f );
		const Vector3D punch( raw_punch.x * scale, raw_punch.y * scale, 0.f );

		random_scope_t random_scope;
		if ( !random_scope )
			return ns_reject( ns_fail_t::rng, tick, fraction );

		using n_nospread::Shot;
		using n_nospread::wrap;
		bool faulted     = false;
		ns_fail_t failure = ns_fail_t::solution;
		Shot command_angle{ };
		std::uint32_t accepted_seed = 0;
		const auto solution = n_nospread::solve(
			{ view.x + punch.x, wrap( view.y + punch.y ) }, inaccuracy + spread,
			[ & ]( const Shot& shot ) {
				std::uint32_t out = 0;
				if ( !seh_ns_seed( fns.seed, Vector3D( shot.pitch, shot.yaw, shot.roll ), tick, out ) )
					faulted = true;
				return out;
			},
			[ & ]( std::uint32_t random ) {
				std::array< float, 2 > offset{ NAN, NAN };
				if ( !seh_ns_calc( fns.calc, static_cast< std::int16_t >( definition ), mode, random + 1, inaccuracy, spread, recoil, &offset[ 0 ], &offset[ 1 ] ) )
					faulted = true;
				return offset;
			},
			[ & ]( const Shot& candidate, std::uint32_t random ) {
				if ( faulted )
					return false;
				const Shot transmitted{ candidate.pitch - punch.x, wrap( candidate.yaw - punch.y ), candidate.roll };
				if ( !n_nospread::valid( transmitted ) ) {
					failure = ns_fail_t::angle;
					return false;
				}
				// subtracting and re-adding punch can cross a native seed bin in float precision
				std::uint32_t server = 0;
				if ( !seh_ns_seed( fns.seed, Vector3D( transmitted.pitch + punch.x, transmitted.yaw + punch.y, transmitted.roll ), tick, server ) || server != random ) {
					failure = ns_fail_t::seed;
					return false;
				}
				command_angle = transmitted;
				accepted_seed = random;
				return true;
			} );
		if ( faulted )
			return ns_reject( ns_fail_t::bindings, tick, fraction );
		if ( !solution )
			return ns_reject( failure, tick, fraction );

		if ( ++g_ns_corrected <= 32 )
			MESSAGE_INFO( "[nospread] corrected history=%d tick=%d seed=%u accuracy=%.6f spread=%.6f angle=(%.5f,%.5f,%.5f) intended=(%.5f,%.5f) auto=%d", index, tick,
			              accepted_seed, inaccuracy, spread, command_angle.pitch, command_angle.yaw, command_angle.roll, view.x + punch.x, wrap( view.y + punch.y ),
			              automatic );
		return ns_fix_t{ index, command_angle, tick, accepted_seed };
	}

	// only the firing sample gets the inverse + roll; camera and base angle keep zero roll
	bool ns_commit( CUserCmd* cmd, const ns_fix_t& fix )
	{
		auto* entry = history_entry( cmd, fix.index );
		if ( !entry || !entry->ViewAngles || !n_nospread::valid( fix.shot ) )
			return false;
		entry->ViewAngles->Angle = Vector3D( fix.shot.pitch, fix.shot.yaw, fix.shot.roll );
		*reinterpret_cast< std::uint32_t* >( reinterpret_cast< std::uint8_t* >( entry->ViewAngles ) + 0x10 ) |= 7u; // x / y / z has bits, roll must serialize
		entry->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
		cmd->CSGOUserCmd.Attack1StartHistoryIndex = fix.index;
		cmd->CSGOUserCmd.SetBits( CSGOUSERCMD_BITS_ATTACK1_START_HISTORY_INDEX );
		return true;
	}

	// aim tracking, cleared when the aim key / weapon stops aiming
	int g_aim_target  = -1;
	int g_aim_pending = -1;
	std::chrono::steady_clock::time_point g_aim_pending_since{ }, g_aim_last_step{ };

	// smooth 1: the angle your shot left with, kept for every later pass of its cmd
	n_aim_step::shot_hold_t g_shot{ };

	// every sample, the shot reads the one it started in
	void write_history( CUserCmd* cmd, const Vector3D& ang )
	{
		auto& hist = cmd->CSGOUserCmd.InputHistoryEntry;
		for ( int i = 0; hist.pRep && i < hist.nCurrentSize; ++i )
			if ( auto* entry = hist.pRep->tElements[ i ]; entry && entry->ViewAngles ) {
				entry->ViewAngles->Angle = ang;
				entry->SetBits( INPUT_HISTORY_BITS_VIEWANGLES );
			}
	}

	// true once per fresh click, first 64 for the log
	bool log_click( CUserCmd* cmd )
	{
		static std::uint32_t s_cmd = 0;
		static int s_count         = 0;
		if ( !cmd->IsHeld( IN_ATTACK ) || !( cmd->ButtonState.ValueChanged & IN_ATTACK ) || s_cmd == cmd->CommandNumber )
			return false;
		s_cmd = cmd->CommandNumber;
		return ++s_count <= 64;
	}

	void reset_aim_tracking( )
	{
		g_aim_target = g_aim_pending = -1;
		g_aim_last_step              = { };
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

		const auto hit_ent = trace_shot( local_pawn, Prediction::ShootPosition( cmd ), *view + get_aim_punch( local_pawn ) * 2.f );
		if ( !hit_ent || !hit_ent->IsEntityPlayer( ) ) {
			g_trigger_holding = false;
			return;
		}

		auto* target = reinterpret_cast< C_CSPlayerPawn* >( hit_ent );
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

// aim step, true = autoshoot wants the press ( on_create_move presses it, after nospread had its say )
static bool run_aim( CUserCmd* cmd, C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, const std::uint16_t weapon_def )
{
	const aim_settings_t settings = weapon_settings( weapon_def );
	g_draw_fov.store( Globals::ActiveWeapon && is_non_gun( weapon_def ) ? 0.f : settings.fov );

	if ( !key_active( GET_VARIABLE( g_variables.m_aimbot_key, key_bind_t ) ) || ( Globals::ActiveWeapon && is_non_gun( weapon_def ) ) ) {
		reset_aim_tracking( );
		return false;
	}

	Vector3D* base_view = cmd->GetViewAngles( );
	Vector3D* cam_view  = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	Vector3D* active_view = ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && cam_view ) ? cam_view : base_view;
	if ( !active_view )
		return false;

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

	// Mori target switch: keep the tracked pawn while another waits out the delay
	struct cand_t {
		float fov            = FLT_MAX;
		Vector3D ang         = { };
		C_CSPlayerPawn* pawn = nullptr;
		int id               = -1;
		bool vis             = false;
	};
	int& s_target = g_aim_target;
	cand_t best{ }, tracked{ };
	int blocked = 0; // in fov, behind a wall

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
		const int id             = ctrl->GetPawnHandle( ).GetEntryIndex( );

		auto try_bone = [ & ]( const int slot ) {
			Vector3D pos{ };
			if ( have & ( 1u << slot ) )
				pos = centers[ slot ];
			else if ( !safe_bone_pos( pawn, k_bones[ slot ], pos ) )
				return;
			const Vector3D ang = normalize_angles( Math::CalculateAngle( local_eye, pos ) );
			const float fov    = angle_fov( cur_aim, ang );
			// Mori: tracked pawn also stays in when only recoil pushed its compensated angle out
			const bool retain = id == s_target && angle_fov( *active_view, ang ) <= max_fov;
			if ( fov > max_fov && !retain )
				return;
			if ( fov >= best.fov && ( id != s_target || fov >= tracked.fov ) )
				return;
			// botox csgo passes_gate: seen, else autowall + min damage through the wall ( autowall alone also gates )
			const bool vis = is_visible( local_pawn, pawn, local_eye, pos );
			if ( ( vis_check || autowall ) && !vis ) {
				++blocked;
				if ( !autowall )
					return;
				const float dmg = n_esp::wall_damage( local_pawn, local_eye, pos, id, k_hitgroups[ slot ] );
				if ( dmg <= 0.f || dmg < static_cast< float >( min_damage ) )
					return;
			}
			const cand_t c{ fov, ang, pawn, id, vis };
			if ( fov < best.fov )
				best = c;
			if ( id == s_target && fov < tracked.fov )
				tracked = c;
		};

		for ( int s = 0; s < 4; ++s )
			if ( hitbox_mask & ( 1u << s ) )
				try_bone( s );
	}

	const auto now = std::chrono::steady_clock::now( );
	const cand_t* sel = best.pawn ? &best : nullptr;
	if ( best.pawn && s_target >= 0 && best.id != s_target ) {
		if ( g_aim_pending != best.id ) {
			g_aim_pending       = best.id;
			g_aim_pending_since = now;
		}
		const float delay = GET_VARIABLE( g_variables.m_aimbot_no_switch, bool ) ? GET_VARIABLE( g_variables.m_aimbot_switch_delay, float ) : 0.f;
		if ( std::chrono::duration< float >( now - g_aim_pending_since ).count( ) < delay )
			sel = tracked.pawn ? &tracked : nullptr; // old target dead / gone: hold still until the delay ends
	} else
		g_aim_pending = -1;
	if ( sel )
		s_target = sel->id;
	else if ( !best.pawn )
		reset_aim_tracking( );
	const bool found = sel != nullptr;

	static Vector3D s_old_punch{ };
	if ( !found ) {
		if ( log_click( cmd ) )
			MESSAGE_INFO( "[aimbot] click: cmd %u no target, %d points in fov blocked, switch delay %d", cmd->CommandNumber, blocked, best.pawn != nullptr );
		g_aim_last_step = { };
		if ( rcs_scale > 0.f && cmd->IsHeld( IN_ATTACK ) && local_pawn->GetShotsFired( ) > 1 ) {
			const Vector3D delta = ( punch - s_old_punch ) * rcs_scale;
			Vector3D rcs_ang     = normalize_angles( *active_view - delta );
			if ( !GET_VARIABLE( g_variables.m_aimbot_silent, bool ) && Interfaces::pCSGOInput )
				Interfaces::pCSGOInput->SetViewAngles( rcs_ang );
			if ( base_view )
				*base_view = rcs_ang;
		}
		s_old_punch = punch;
		return false;
	}
	s_old_punch = punch;

	if ( GET_VARIABLE( g_variables.m_aimbot_autoscope, bool ) && is_sniper( weapon_def ) &&
	     !read_schema< bool >( local_pawn, "C_CSPlayerPawn", "m_bIsScoped", false ) ) {
		cmd->SetButton( IN_SECOND_ATTACK, true );
		return false;
	}

	const Vector3D target = normalize_angles( sel->ang - punch * rcs_scale );

	const bool silent  = GET_VARIABLE( g_variables.m_aimbot_silent, bool );
	const float smooth = silent ? 1.f : ( std::max )( settings.smooth, 1.f );
	Vector3D final_ang = *active_view;
	const float off_before = angle_fov( *active_view, target ); // active_view is the live camera, SetViewAngles below moves it
	if ( smooth > 1.f ) {
		// time based ( Mori ): 1/smooth per 64 Hz tick, so 2-5 CreateMove passes / fps no longer speed it up
		float dt = g_aim_last_step.time_since_epoch( ).count( ) ? std::chrono::duration< float >( now - g_aim_last_step ).count( ) : 1.f / 64.f;
		dt              = std::clamp( dt, 0.f, 0.1f );
		g_aim_last_step = now;
		const float alpha = n_aim_step::share( smooth, dt );
		final_ang.x += ( target.x - active_view->x ) * alpha;
		final_ang.y += normalize_yaw( target.y - active_view->y ) * alpha;
		final_ang = normalize_angles( final_ang );
	} else {
		final_ang = target;
	}

	if ( !silent && Interfaces::pCSGOInput )
		Interfaces::pCSGOInput->SetViewAngles( final_ang );

	if ( base_view )
		*base_view = final_ang;

	write_history( cmd, final_ang );

	const bool ready = cmd->IsHeld( IN_ATTACK ) && Globals::ActiveWeapon && Globals::ActiveWeapon->GetClip( ) > 0 &&
	                   Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) ) + 1;
	g_shot.take( cmd->CommandNumber, smooth, ready, final_ang.x, final_ang.y );
	if ( log_click( cmd ) )
		MESSAGE_INFO( "[aimbot] click: cmd %u target %d was %.2f deg off, shot %.2f deg off, smooth %.1f ready %d", cmd->CommandNumber, sel->id, off_before,
		              angle_fov( final_ang, target ), smooth, ready );

	if ( !GET_VARIABLE( g_variables.m_aimbot_autoshoot, bool ) || !Globals::ActiveWeapon )
		return false;
	// shoot only once the bullet lands ( was: fired on the first smoothed step = miss, then snap ); wall targets = angle reached
	const bool on_target = angle_fov( final_ang, target ) < 0.25f ||
	                       ( sel->vis && reinterpret_cast< void* >( trace_shot( local_pawn, local_eye, final_ang + punch * 2.f ) ) == sel->pawn );
	return on_target && Globals::ActiveWeapon->GetClip( ) > 0 &&
	       Globals::ActiveWeapon->GetNextPrimaryAttackTick( ) <= static_cast< int >( local_ctrl->GetTickBase( ) );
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
	bool fire = run_aim( cmd, local_pawn, local_ctrl, weapon_def );
	// the game rebuilds the cmd 2-5 times: later passes have the shot's own recoil in, and may have lost the key or target
	if ( g_shot.holds( cmd->CommandNumber ) )
		write_history( cmd, Vector3D( g_shot.pitch, g_shot.yaw, 0.f ) );

	// Mori: manual shots ( yours / triggerbot ) and autoshoot get the inverse; autoshoot never fires a shot without one
	const bool manual = cmd->IsHeld( IN_ATTACK ) && !fire;
	if ( GET_VARIABLE( g_variables.m_aimbot_nospread, bool ) && ( fire || manual ) && Globals::ActiveWeapon && !is_non_gun( weapon_def ) ) {
		const Vector3D* view = cmd->GetViewAngles( );
		const auto fix       = view ? ns_prepare( cmd, Globals::ActiveWeapon, weapon_def, *view, get_aim_punch( local_pawn ), fire ) : std::nullopt;
		if ( !fix || !ns_commit( cmd, *fix ) )
			fire = false;
	}

	if ( fire ) {
		cmd->SetButton( IN_ATTACK, true );
		cmd->AddSubtickButton( IN_ATTACK, true, 0.f );
	}
}

void f_aimbot::on_event( void*, const char* ) { }
void f_aimbot::on_level_init( const char* )
{
	g_trigger_holding = false;
	g_shot            = { };
	reset_aim_tracking( );
	n_grenade_aim::reset( );
}
void f_aimbot::on_level_shutdown( )
{
	g_trigger_holding = false;
	n_grenade_aim::reset( );
}
