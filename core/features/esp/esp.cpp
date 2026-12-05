#define NOMINMAX
#include "esp.h"
#include "esp_weapons.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/bone_system.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
	std::mutex g_esp_mutex;
	std::vector< n_esp::esp_draw_cmd_t > g_esp_cmds;

	struct player_anim_state_t {
		float animated_health = 1.f;
		float alpha           = 0.f;
	};
	std::unordered_map< int, player_anim_state_t > g_player_anim;

	float now_seconds( )
	{
		static const auto start = std::chrono::steady_clock::now( );
		return std::chrono::duration< float >( std::chrono::steady_clock::now( ) - start ).count( );
	}

	bool esp_bind_active( const key_bind_t& bind )
	{
		if ( !GET_VARIABLE( g_variables.m_players, bool ) )
			return false;

		DWORD process = 0;
		GetWindowThreadProcessId( GetForegroundWindow( ), &process );
		const bool focused = process == GetCurrentProcessId( );
		const bool blocked = g_menu.m_opened || !focused;
		const auto down    = [ & ]( const int key ) { return key > 0 && key < 256 && focused && ( GetAsyncKeyState( key ) & 0x8000 ) != 0; };

		switch ( bind.m_key_style ) {
		case 0: return true;
		case 1: return down( bind.m_key ) && !blocked;
		case 2: {
			static bool was_down = false;
			static bool on       = true;
			const bool is_down   = down( bind.m_key );
			if ( was_down && !is_down && !blocked )
				on = !on;
			was_down = is_down;
			return on;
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

	template< typename T >
	void write_schema( void* base, const char* cls, const char* field, const T value )
	{
		if ( !base )
			return;
		const std::uint32_t off = SchemaManager::GetOffset( cls, field );
		if ( !off )
			return;
		*reinterpret_cast< T* >( reinterpret_cast< std::uintptr_t >( base ) + off ) = value;
	}

	void seh_write_glow( std::uint8_t* glow, const std::uint32_t type_off, const std::uint32_t color_off, const std::uint32_t glowing_off,
	                     const bool enable, const std::uint32_t rgba )
	{
		__try {
			if ( !enable ) {
				*reinterpret_cast< bool* >( glow + glowing_off ) = false;
				return;
			}
			if ( type_off )
				*reinterpret_cast< std::int32_t* >( glow + type_off ) = 3;
			*reinterpret_cast< std::uint32_t* >( glow + color_off ) = rgba;
			*reinterpret_cast< bool* >( glow + glowing_off )        = true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void apply_glow( C_BaseEntity* entity, const bool enable, const c_color& col, const float alpha_scale = 1.f )
	{
		if ( !entity )
			return;
		static const std::uint32_t glow_off    = SchemaManager::GetOffset( "C_BaseModelEntity", "m_Glow" );
		static const std::uint32_t type_off    = SchemaManager::GetOffset( "CGlowProperty", "m_iGlowType" );
		static const std::uint32_t color_off   = SchemaManager::GetOffset( "CGlowProperty", "m_glowColorOverride" );
		static const std::uint32_t glowing_off = SchemaManager::GetOffset( "CGlowProperty", "m_bGlowing" );
		if ( !glow_off || !color_off || !glowing_off )
			return;

		auto* glow           = reinterpret_cast< std::uint8_t* >( entity ) + glow_off;
		const std::uint8_t a = static_cast< std::uint8_t >( std::clamp( col[ 3 ] * alpha_scale, 0.f, 255.f ) );
		const std::uint32_t rgba = static_cast< std::uint32_t >( col[ 0 ] ) | ( static_cast< std::uint32_t >( col[ 1 ] ) << 8 ) |
		                           ( static_cast< std::uint32_t >( col[ 2 ] ) << 16 ) | ( static_cast< std::uint32_t >( a ) << 24 );
		seh_write_glow( glow, type_off, color_off, glowing_off, enable, rgba );
	}

	void angle_vectors( const Vector3D& angles, Vector3D* forward )
	{
		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const float sp = std::sin( angles.x * k_rad ), cp = std::cos( angles.x * k_rad );
		const float sy = std::sin( angles.y * k_rad ), cy = std::cos( angles.y * k_rad );
		if ( forward )
			*forward = Vector3D( cp * cy, cp * sy, -sp );
	}

	Matrix3x4_t angle_matrix( const Vector3D& angles, const Vector3D& origin )
	{
		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const float sp = std::sin( angles.x * k_rad ), cp = std::cos( angles.x * k_rad );
		const float sy = std::sin( angles.y * k_rad ), cy = std::cos( angles.y * k_rad );
		const float sr = std::sin( angles.z * k_rad ), cr = std::cos( angles.z * k_rad );

		Matrix3x4_t m{ };
		m.data[ 0 ][ 0 ] = cp * cy;
		m.data[ 1 ][ 0 ] = cp * sy;
		m.data[ 2 ][ 0 ] = -sp;
		m.data[ 0 ][ 1 ] = sr * sp * cy - cr * sy;
		m.data[ 1 ][ 1 ] = sr * sp * sy + cr * cy;
		m.data[ 2 ][ 1 ] = sr * cp;
		m.data[ 0 ][ 2 ] = cr * sp * cy + sr * sy;
		m.data[ 1 ][ 2 ] = cr * sp * sy - sr * cy;
		m.data[ 2 ][ 2 ] = cr * cp;
		m.data[ 0 ][ 3 ] = origin.x;
		m.data[ 1 ][ 3 ] = origin.y;
		m.data[ 2 ][ 3 ] = origin.z;
		return m;
	}

	bool trace_visible( C_CSPlayerPawn* local_pawn, C_CSPlayerPawn* target_pawn, const Vector3D& from, const Vector3D& to )
	{
		if ( !local_pawn || !target_pawn )
			return false;
		CRay ray{ };
		CTraceFilter filter{ local_pawn, MASK_SHOT, 3, 15 };
		CGameTrace trace{ };
		__try {
			if ( !TraceManager::TraceShape( from, to, &ray, &filter, &trace ) )
				return true;
			return trace.Fraction > 0.97f || trace.Entity == target_pawn;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return true;
		}
	}

	bool safe_read_bones( C_CSPlayerPawn* pawn, std::vector< n_esp::esp_skeleton_edge_t >& edges, Vector3D& out_head )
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

			out_head = bones[ BONE_HEAD_0 ].position;

			static constexpr std::pair< int, int > k_bone_pairs[] = {
				{ BONE_HEAD_0, BONE_NECK_0 },
				{ BONE_NECK_0, BONE_SPINE_3 },
				{ BONE_SPINE_3, BONE_SPINE_2 },
				{ BONE_SPINE_2, BONE_SPINE_1 },
				{ BONE_SPINE_1, BONE_SPINE_0 },
				{ BONE_SPINE_0, BONE_PELVIS },
				{ BONE_SPINE_3, BONE_CLAVICLE_L },
				{ BONE_CLAVICLE_L, BONE_ARM_UPPER_L },
				{ BONE_ARM_UPPER_L, BONE_ARM_LOWER_L },
				{ BONE_ARM_LOWER_L, BONE_HAND_L },
				{ BONE_SPINE_3, BONE_CLAVICLE_R },
				{ BONE_CLAVICLE_R, BONE_ARM_UPPER_R },
				{ BONE_ARM_UPPER_R, BONE_ARM_LOWER_R },
				{ BONE_ARM_LOWER_R, BONE_HAND_R },
				{ BONE_PELVIS, BONE_LEG_UPPER_L },
				{ BONE_LEG_UPPER_L, BONE_LEG_LOWER_L },
				{ BONE_LEG_LOWER_L, BONE_ANKLE_L },
				{ BONE_PELVIS, BONE_LEG_UPPER_R },
				{ BONE_LEG_UPPER_R, BONE_LEG_LOWER_R },
				{ BONE_LEG_LOWER_R, BONE_ANKLE_R },
			};

			edges.reserve( std::size( k_bone_pairs ) );
			for ( const auto& [ c, p ] : k_bone_pairs ) {
				n_esp::esp_skeleton_edge_t e;
				e.child      = c;
				e.parent     = p;
				e.child_pos  = bones[ c ].position;
				e.parent_pos = bones[ p ].position;
				edges.push_back( e );
			}
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool w2s_live( const Vector3D& world, Vector2D& screen )
	{
		return Math::WorldToScreen( world, screen );
	}

	void draw_oof_arrow( const Vector3D& local_eye, const Vector3D& local_angles, const Vector3D& target_origin, const bool visible,
	                     const float alpha, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const float screen_w = static_cast< float >( g_ctx.m_width );
		const float screen_h = static_cast< float >( g_ctx.m_height );
		if ( screen_w <= 1.f || screen_h <= 1.f )
			return;

		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const Vector3D delta  = target_origin - local_eye;
		const float yaw_delta = std::atan2( delta.y, delta.x ) - local_angles.y * k_rad;

		// Screen space direction: up = forward (0), right = +90 deg clockwise
		const float dir_x = -std::sin( yaw_delta );
		const float dir_y = -std::cos( yaw_delta );

		const float radius = static_cast< float >( GET_VARIABLE( g_variables.m_out_of_fov_arrows_distance, int ) );
		const float w      = GET_VARIABLE( g_variables.m_out_of_fov_arrows_width, float );
		const float h      = GET_VARIABLE( g_variables.m_out_of_fov_arrows_height, float );

		const ImVec2 center( screen_w * 0.5f, screen_h * 0.5f );
		const ImVec2 pos( center.x + dir_x * radius, center.y + dir_y * radius );

		const c_color col = visible ? GET_VARIABLE( g_variables.m_out_of_fov_arrows_color, c_color )
		                            : GET_VARIABLE( g_variables.m_out_of_fov_arrows_wall_color, c_color );
		n_esp::push_ring_arrow( out, pos, dir_x, dir_y, w, h, col.get_u32( alpha ) );
	}

	void collect_players( C_CSPlayerPawn* local_pawn, CCSPlayerController* local_ctrl, const std::vector< Cache::Entities >& entities,
	                      std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const bool esp_on  = esp_bind_active( GET_VARIABLE( g_variables.m_players_key, key_bind_t ) );
		const bool glow_on = GET_VARIABLE( g_variables.m_glow_enable, bool );
		if ( !esp_on && !glow_on )
			return;

		const Vector3D local_eye    = local_pawn->GetEyePosition( );
		const Vector3D local_angles = read_schema< Vector3D >( local_pawn, "C_CSPlayerPawn", "m_angEyeAngles" );
		const uint8_t local_team    = local_pawn->GetTeamNum( );
		const bool teammates        = GET_VARIABLE( g_variables.m_players_teammates, bool );
		const float max_dist        = GET_VARIABLE( g_variables.m_players_max_distance, float );
		const bool dist_fade        = GET_VARIABLE( g_variables.m_players_distance_fade, bool );

		static float last_time = now_seconds( );
		const float cur_time   = now_seconds( );
		const float dt         = std::clamp( cur_time - last_time, 0.001f, 0.1f );
		last_time              = cur_time;

		for ( const auto& entry : entities ) {
			if ( !entry.pBaseEntity )
				continue;

			const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding( );
			if ( !binding || !binding->szName || std::strcmp( binding->szName, "CCSPlayerController" ) != 0 )
				continue;

			auto* ctrl = reinterpret_cast< CCSPlayerController* >( entry.pBaseEntity );
			if ( ctrl == local_ctrl )
				continue;

			const C_BaseHandle pawn_handle = ctrl->GetPawnHandle( );
			if ( !pawn_handle.IsValid( ) )
				continue;

			auto* pawn = reinterpret_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( pawn_handle ) );
			if ( !pawn || pawn == local_pawn )
				continue;

			const int health = pawn->GetHealth( );
			if ( health <= 0 )
				continue;

			const bool dormant = read_schema< bool >( pawn->GetSceneNode( ), "CGameSceneNode", "m_bDormant", false );
			if ( dormant )
				continue;

			if ( !teammates && pawn->GetTeamNum( ) == local_team ) {
				apply_glow( pawn, false, { } );
				continue;
			}

			const Vector3D origin = pawn->GetSceneNode( ) ? pawn->GetSceneNode( )->GetAbsOrigin( ) : Vector3D{ };
			const float dist      = ( origin - local_eye ).Length( );

			if ( max_dist > 0.f && dist > max_dist ) {
				apply_glow( pawn, false, { } );
				continue;
			}

			float alpha = 1.f;
			if ( max_dist > 0.f && dist_fade )
				alpha = std::clamp( 1.f - ( dist / max_dist - 0.7f ) / 0.3f, 0.f, 1.f );
			if ( alpha <= 0.01f ) {
				apply_glow( pawn, false, { } );
				continue;
			}

			Vector3D head_pos = pawn->GetEyePosition( );
			n_esp::esp_player_t player;
			safe_read_bones( pawn, player.skeleton_edges, head_pos );
			player.visible = trace_visible( local_pawn, pawn, local_eye, head_pos );

			if ( glow_on ) {
				float glow_alpha = alpha;
				if ( GET_VARIABLE( g_variables.m_glow_pulse, bool ) ) {
					const float spd = GET_VARIABLE( g_variables.m_glow_pulse_speed, float );
					const float min_p = GET_VARIABLE( g_variables.m_glow_pulse_min, float ) / 100.f;
					const float t = 0.5f + 0.5f * std::sin( now_seconds( ) * spd * 6.2831853f );
					glow_alpha *= min_p + ( 1.f - min_p ) * t;
				}
				const c_color gcol = player.visible ? GET_VARIABLE( g_variables.m_glow_vis_color, c_color )
				                                    : GET_VARIABLE( g_variables.m_glow_invis_color, c_color );
				apply_glow( pawn, true, gcol, glow_alpha );
			} else {
				apply_glow( pawn, false, { } );
			}

			if ( !esp_on )
				continue;

			player.alpha    = alpha;
			player.distance = dist;
			player.health   = health;

			const int max_hp = ( std::max )( pawn->GetMaxHealth( ), 100 );
			const float target_hp_factor = std::clamp( static_cast< float >( health ) / static_cast< float >( max_hp ), 0.f, 1.f );

			auto& anim           = g_player_anim[ entry.EntityIndex ];
			anim.animated_health += ( target_hp_factor - anim.animated_health ) * std::clamp( dt * 12.f, 0.f, 1.f );
			player.health_factor = anim.animated_health;

			const char* raw_name = ctrl->GetName( );
			player.name          = raw_name ? raw_name : "player";
			player.bot           = read_schema< std::uint64_t >( ctrl, "CBasePlayerController", "m_steamID", 1 ) == 0;

			BoundingBox bbox{ };
			if ( !Math::CalculateBoundingBox( pawn, bbox ) ) {
				if ( GET_VARIABLE( g_variables.m_out_of_fov_arrows, bool ) )
					draw_oof_arrow( local_eye, local_angles, origin, player.visible, alpha, out );
				continue;
			}

			player.box.left   = static_cast< float >( bbox.x );
			player.box.top    = static_cast< float >( bbox.y );
			player.box.width  = static_cast< float >( bbox.w );
			player.box.height = static_cast< float >( bbox.h );
			player.box.right  = player.box.left + player.box.width;
			player.box.bottom = player.box.top + player.box.height;

			if ( auto* col = pawn->GetCollisionProperty( ) ) {
				player.has_obb  = true;
				player.obb_mins = col->GetMins( );
				player.obb_maxs = col->GetMaxs( );
				const Vector3D ang = read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_angEyeAngles" );
				player.frame    = angle_matrix( Vector3D( 0.f, ang.y, 0.f ), origin );
			}

			// Weapon & ammo
			if ( auto* ws = pawn->GetWeaponServices( ) ) {
				const C_BaseHandle wh = ws->GetWeaponHandle( );
				if ( wh.IsValid( ) ) {
					if ( auto* weapon = reinterpret_cast< C_CSWeapon* >( EntitySystem::GetEntityByHandle( wh ) ) ) {
						const std::uint16_t def_idx =
							reinterpret_cast< C_BaseEntity* >( weapon )->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
						player.weapon_def_idx     = def_idx;
						const auto winfo          = n_esp::get_weapon_info( def_idx );
						const int clip            = weapon->GetClip( );
						if ( winfo.m_max_clip > 0 && clip >= 0 )
							player.ammo_factor = std::clamp( static_cast< float >( clip ) / static_cast< float >( winfo.m_max_clip ), 0.f, 1.f );
					}
				}
			}

			// Money & flags
			if ( auto* money_svc = read_schema< void* >( ctrl, "CCSPlayerController", "m_pInGameMoneyServices" ) )
				player.money = read_schema< int >( money_svc, "CCSPlayerController_InGameMoneyServices", "m_iAccount" );

			const int armor = pawn->GetArmor( );
			player.flags[ player_flag_armor ]   = armor > 0;
			player.flags[ player_flag_helmet ]  = pawn->GetItemServcices( ) && pawn->GetItemServcices( )->HasHelmet( );
			player.flags[ player_flag_kit ]     = read_schema< bool >( pawn->GetItemServcices( ), "CCSPlayer_ItemServices", "m_bHasDefuser" );
			player.flags[ player_flag_defusing ] = read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bIsDefusing" );
			player.flags[ player_flag_walking ] = read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bIsWalking" );
			player.flags[ player_flag_scoped ]  = read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bIsScoped" );
			player.flags[ player_flag_flashed ] = read_schema< float >( pawn, "C_CSPlayerPawn", "m_flFlashOverlayAlpha" ) > 0.1f;
			player.flags[ player_flag_immunity ] = read_schema< bool >( pawn, "C_CSPlayerPawn", "m_bGunGameImmunity" );
			player.flags[ player_flag_flashkill ] = health <= 2;

			// Line of sight
			const Vector3D eye_ang = read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_angEyeAngles" );
			Vector3D fwd{ };
			angle_vectors( eye_ang, &fwd );
			player.has_los   = true;
			player.los_start = head_pos;
			player.los_end   = head_pos + fwd * 120.f;

			n_esp::draw_player( player, w2s_live, out );
		}
	}

	void collect_edicts( C_CSPlayerPawn* local_pawn, const std::vector< Cache::Entities >& entities, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const bool want_weapons  = GET_VARIABLE( g_variables.m_dropped_weapons, bool );
		const bool want_bomb     = GET_VARIABLE( g_variables.m_bomb_esp, bool ) || GET_VARIABLE( g_variables.m_bomb_timer_bar, bool );
		const bool want_nades    = GET_VARIABLE( g_variables.m_thrown_objects, bool ) || GET_VARIABLE( g_variables.m_grenade_warning, bool );
		if ( !want_weapons && !want_bomb && !want_nades )
			return;

		const Vector3D local_origin = local_pawn->GetSceneNode( ) ? local_pawn->GetSceneNode( )->GetAbsOrigin( ) : Vector3D{ };
		const float cur_time        = GlobalVars::CurTime( );

		for ( const auto& entry : entities ) {
			if ( !entry.pBaseEntity )
				continue;

			const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding( );
			if ( !binding || !binding->szName )
				continue;

			const char* cls = binding->szName;

			// 1. Planted C4
			if ( want_bomb && std::strcmp( cls, "C_PlantedC4" ) == 0 ) {
				const bool ticking = read_schema< bool >( entry.pBaseEntity, "C_PlantedC4", "m_bBombTicking", true );
				const bool defused = read_schema< bool >( entry.pBaseEntity, "C_PlantedC4", "m_bBombDefused", false );
				if ( ticking && !defused ) {
					const float blow_time   = read_schema< float >( entry.pBaseEntity, "C_PlantedC4", "m_flC4Blow", 0.f );
					const float time_left   = ( std::max )( blow_time - cur_time, 0.f );
					const bool being_def    = read_schema< bool >( entry.pBaseEntity, "C_PlantedC4", "m_bBeingDefused", false );
					const float def_end     = read_schema< float >( entry.pBaseEntity, "C_PlantedC4", "m_flDefuseCountDown", 0.f );
					const float def_left    = being_def ? ( std::max )( def_end - cur_time, 0.f ) : 0.f;
					const bool can_defuse   = !being_def || ( def_end <= blow_time );

					const c_color col = being_def ? ( can_defuse ? GET_VARIABLE( g_variables.m_bomb_esp_defuse_color, c_color )
					                                             : GET_VARIABLE( g_variables.m_bomb_esp_fail_color, c_color ) )
					                              : GET_VARIABLE( g_variables.m_bomb_esp_color, c_color );

					if ( GET_VARIABLE( g_variables.m_bomb_esp, bool ) && entry.pBaseEntity->GetSceneNode( ) ) {
						Vector2D screen{ };
						if ( w2s_live( entry.pBaseEntity->GetSceneNode( )->GetAbsOrigin( ), screen ) ) {
							float y = screen.y;
							if ( GET_VARIABLE( g_variables.m_bomb_esp_icon, bool ) ) {
								const char* icon   = reinterpret_cast< const char* >( u8"\uE031" );
								const ImVec2 isize = n_esp::measure_text( n_esp::esp_font_icon, icon );
								n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( screen.x - isize.x * 0.5f, y ), icon, col.get_u32( ), 0xFF000000u, 1 );
								y += isize.y + 2.f;
							}
							if ( GET_VARIABLE( g_variables.m_bomb_esp_timer, bool ) ) {
								char buf[ 32 ]{ };
								if ( being_def )
									std::snprintf( buf, sizeof( buf ), "%.1fs (def %.1fs)", time_left, def_left );
								else
									std::snprintf( buf, sizeof( buf ), "%.1fs", time_left );
								const ImVec2 tsize = n_esp::measure_text( n_esp::esp_font_text, buf );
								n_esp::push_text( out, n_esp::esp_font_text, ImVec2( screen.x - tsize.x * 0.5f, y ), buf, col.get_u32( ), 0xFF000000u, 1 );
							}
						}
					}

					if ( GET_VARIABLE( g_variables.m_bomb_timer_bar, bool ) ) {
						const float sw   = static_cast< float >( g_ctx.m_width );
						const float frac = std::clamp( time_left / 40.f, 0.f, 1.f );
						const float bar_y = static_cast< float >( GET_VARIABLE( g_variables.m_bomb_timer_bar_position, int ) );
						const float bar_w = sw * 0.35f;
						const float bar_x = ( sw - bar_w ) * 0.5f;
						n_esp::push_rect_filled( out, ImVec2( bar_x - 1.f, bar_y - 1.f ), ImVec2( bar_x + bar_w + 1.f, bar_y + 7.f ), 0xB4000000u );
						n_esp::push_rect_filled( out, ImVec2( bar_x, bar_y ), ImVec2( bar_x + bar_w * frac, bar_y + 6.f ), col.get_u32( ) );
						char buf[ 32 ]{ };
						std::snprintf( buf, sizeof( buf ), "c4: %.1fs", time_left );
						const ImVec2 tsz = n_esp::measure_text( n_esp::esp_font_small, buf );
						n_esp::push_text( out, n_esp::esp_font_small, ImVec2( sw * 0.5f - tsz.x * 0.5f, bar_y - tsz.y - 2.f ), buf, col.get_u32( ), 0xFF000000u, 2 );
					}
				}
				continue;
			}

			// 2. Thrown projectiles
			if ( want_nades && std::strstr( cls, "Projectile" ) != nullptr ) {
				if ( !entry.pBaseEntity->GetSceneNode( ) )
					continue;
				const Vector3D pos = entry.pBaseEntity->GetSceneNode( )->GetAbsOrigin( );
				Vector2D screen{ };
				if ( !w2s_live( pos, screen ) )
					continue;

				const char* nade_name = "grenade";
				const char* nade_icon = reinterpret_cast< const char* >( u8"\uE02C" );
				bool dangerous        = false;
				if ( std::strstr( cls, "HEGrenade" ) ) {
					nade_name = "he";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02C" );
					dangerous = true;
				} else if ( std::strstr( cls, "Flashbang" ) ) {
					nade_name = "flash";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02B" );
				} else if ( std::strstr( cls, "Smoke" ) ) {
					nade_name = "smoke";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02D" );
				} else if ( std::strstr( cls, "Molotov" ) || std::strstr( cls, "Incendiary" ) ) {
					nade_name = "molotov";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02E" );
					dangerous = true;
				} else if ( std::strstr( cls, "Decoy" ) ) {
					nade_name = "decoy";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02F" );
				}

				float y = screen.y;
				if ( GET_VARIABLE( g_variables.m_thrown_objects, bool ) ) {
					if ( GET_VARIABLE( g_variables.m_thrown_objects_icon, bool ) ) {
						const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_icon, nade_icon );
						n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( screen.x - sz.x * 0.5f, y ), nade_icon,
						                  GET_VARIABLE( g_variables.m_thrown_objects_icon_color, c_color ).get_u32( ), 0xFF000000u, 1 );
						y += sz.y + 1.f;
					}
					if ( GET_VARIABLE( g_variables.m_thrown_objects_name, bool ) ) {
						const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, nade_name );
						n_esp::push_text( out, n_esp::esp_font_small, ImVec2( screen.x - sz.x * 0.5f, y ), nade_name,
						                  GET_VARIABLE( g_variables.m_thrown_objects_name_color, c_color ).get_u32( ), 0xFF000000u, 2 );
					}
				}

				if ( GET_VARIABLE( g_variables.m_grenade_warning, bool ) && dangerous ) {
					const float dist = ( pos - local_origin ).Length( );
					if ( dist < 400.f ) {
						n_esp::esp_draw_cmd_t circ;
						circ.type      = n_esp::e_cmd_type::circle;
						circ.p1        = ImVec2( screen.x, screen.y );
						circ.radius    = 14.f;
						circ.col1      = 0xFF4040FFu;
						circ.thickness = 2.f;
						out.push_back( circ );
					}
				}
				continue;
			}

			// 3. Dropped weapons (unowned C_EconEntity with valid item def index)
			if ( want_weapons && ( std::strncmp( cls, "C_Weapon", 8 ) == 0 || std::strcmp( cls, "C_AK47" ) == 0 ||
			                       std::strcmp( cls, "C_DEagle" ) == 0 || std::strcmp( cls, "C_C4" ) == 0 ) ) {
				const C_BaseHandle owner = read_schema< C_BaseHandle >( entry.pBaseEntity, "C_BaseEntity", "m_hOwnerEntity" );
				if ( owner.IsValid( ) )
					continue;

				const std::uint16_t def_idx = entry.pBaseEntity->GetAttributeManager( ).GetEconItemView( ).GetDefinitionIndex( );
				if ( def_idx == 0 )
					continue;

				if ( GET_VARIABLE( g_variables.m_dropped_weapons_glow, bool ) ) {
					const Vector3D wpos = entry.pBaseEntity->GetSceneNode( ) ? entry.pBaseEntity->GetSceneNode( )->GetAbsOrigin( ) : Vector3D{ };
					const bool wvis     = trace_visible( local_pawn, reinterpret_cast< C_CSPlayerPawn* >( entry.pBaseEntity ), local_pawn->GetEyePosition( ), wpos );
					const c_color wgcol = wvis ? GET_VARIABLE( g_variables.m_dropped_weapons_glow_vis_color, c_color )
					                           : GET_VARIABLE( g_variables.m_dropped_weapons_glow_invis_color, c_color );
					apply_glow( entry.pBaseEntity, true, wgcol );
				} else {
					apply_glow( entry.pBaseEntity, false, { } );
				}

				BoundingBox bbox{ };
				if ( !Math::CalculateBoundingBox( entry.pBaseEntity, bbox ) )
					continue;

				const float l = static_cast< float >( bbox.x );
				const float t = static_cast< float >( bbox.y );
				const float r = l + static_cast< float >( bbox.w );
				const float b = t + static_cast< float >( bbox.h );

				if ( GET_VARIABLE( g_variables.m_dropped_weapons_box, bool ) ) {
					const std::uint32_t col  = GET_VARIABLE( g_variables.m_dropped_weapons_box_color, c_color ).get_u32( );
					const std::uint32_t ocol = GET_VARIABLE( g_variables.m_dropped_weapons_box_outline_color, c_color ).get_u32( );
					const bool outline       = GET_VARIABLE( g_variables.m_dropped_weapons_box_outline, bool );
					if ( GET_VARIABLE( g_variables.m_dropped_weapons_box_corner, bool ) ) {
						if ( outline )
							n_esp::push_corner_rect( out, l, t, r, b, ocol, 3.f );
						n_esp::push_corner_rect( out, l, t, r, b, col, 1.f );
					} else {
						if ( outline )
							n_esp::push_rect( out, ImVec2( l - 1.f, t - 1.f ), ImVec2( r + 1.f, b + 1.f ), ocol, 1.f );
						n_esp::push_rect( out, ImVec2( l, t ), ImVec2( r, b ), col, 1.f );
					}
				}

				const auto winfo = n_esp::get_weapon_info( def_idx );
				float y          = b + 2.f;
				if ( GET_VARIABLE( g_variables.m_dropped_weapons_name, bool ) ) {
					const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, winfo.m_name );
					n_esp::push_text( out, n_esp::esp_font_small, ImVec2( ( l + r - sz.x ) * 0.5f, y ), winfo.m_name,
					                  GET_VARIABLE( g_variables.m_dropped_weapons_name_color, c_color ).get_u32( ), 0xFF000000u, 2 );
					y += sz.y + 1.f;
				}
				if ( GET_VARIABLE( g_variables.m_dropped_weapons_icon, bool ) && winfo.m_icon[ 0 ] ) {
					const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_icon, winfo.m_icon );
					n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( ( l + r - sz.x ) * 0.5f, y ), winfo.m_icon,
					                  GET_VARIABLE( g_variables.m_dropped_weapons_icon_color, c_color ).get_u32( ), 0xFF000000u, 1 );
				}
			}
		}
	}
}

void f_esp::setup( ) { }

void f_esp::shutdown( )
{
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}

void f_esp::on_frame_stage( int ) { }
void f_esp::on_override_view( CViewSetup* ) { }

void f_esp::on_paint( )
{
	if ( g_ctx.m_unloading || !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) ) {
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	C_CSPlayerPawn* local_pawn       = C_CSPlayerPawn::GetLocalPlayer( );
	CCSPlayerController* local_ctrl  = CCSPlayerController::GetLocalPlayer( );
	if ( !local_pawn ) {
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	const auto entities = Cache::GetEntitiesFromCache( );
	std::vector< n_esp::esp_draw_cmd_t > cmds;
	cmds.reserve( 256 );

	collect_players( local_pawn, local_ctrl, entities, cmds );
	collect_edicts( local_pawn, entities, cmds );

	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds = std::move( cmds );
}

void f_esp::on_render( ImDrawList* list )
{
	if ( !list )
		return;

	std::vector< n_esp::esp_draw_cmd_t > local_cmds;
	{
		std::lock_guard lock( g_esp_mutex );
		if ( g_esp_cmds.empty( ) )
			return;
		local_cmds = g_esp_cmds;
	}

	n_esp::render_commands( list, local_cmds );
}

void f_esp::on_create_move( CUserCmd* ) { }
void f_esp::on_event( void*, const char* ) { }
void f_esp::on_level_init( const char* )
{
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
void f_esp::on_level_shutdown( )
{
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
