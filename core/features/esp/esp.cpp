#define NOMINMAX
#include "esp.h"
#include "esp_weapons.h"
#include "../materials/materials.h"
#include "../view/view.h"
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
#include <cfloat>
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

	struct glow_state_t {
		bool enable        = false;
		std::uint32_t rgba = 0;
	};
	// keyed by CGlowProperty*; next = built this paint, live = re-applied in the DrawGlow hook ( game resets glow mid-frame )
	std::mutex g_glow_mutex;
	std::unordered_map< std::uint8_t*, glow_state_t > g_glow_next, g_glow_live;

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

	struct glow_offsets_t {
		std::uint32_t glow, type, color, glowing;
	};
	const glow_offsets_t& glow_offsets( )
	{
		static const glow_offsets_t o{ SchemaManager::GetOffset( "C_BaseModelEntity", "m_Glow" ), SchemaManager::GetOffset( "CGlowProperty", "m_iGlowType" ),
		                               SchemaManager::GetOffset( "CGlowProperty", "m_glowColorOverride" ), SchemaManager::GetOffset( "CGlowProperty", "m_bGlowing" ) };
		return o;
	}

	// true = game had changed our values since last write
	bool seh_glow_differs( std::uint8_t* glow, const std::uint32_t color_off, const std::uint32_t glowing_off, const bool enable, const std::uint32_t rgba )
	{
		__try {
			const bool on = *reinterpret_cast< bool* >( glow + glowing_off );
			if ( on != enable )
				return true;
			return enable && *reinterpret_cast< std::uint32_t* >( glow + color_off ) != rgba;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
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
		const glow_offsets_t& o = glow_offsets( );
		if ( !o.glow || !o.color || !o.glowing )
			return;

		auto* glow           = reinterpret_cast< std::uint8_t* >( entity ) + o.glow;
		const std::uint8_t a = static_cast< std::uint8_t >( std::clamp( col[ 3 ] * alpha_scale, 0.f, 255.f ) );
		const std::uint32_t rgba = static_cast< std::uint32_t >( col[ 0 ] ) | ( static_cast< std::uint32_t >( col[ 1 ] ) << 8 ) |
		                           ( static_cast< std::uint32_t >( col[ 2 ] ) << 16 ) | ( static_cast< std::uint32_t >( a ) << 24 );
		seh_write_glow( glow, o.type, o.color, o.glowing, enable, rgba );
		g_glow_next[ glow ] = { enable, rgba };
	}

	void publish_glow( )
	{
		std::lock_guard lock( g_glow_mutex );
		g_glow_live.swap( g_glow_next );
		g_glow_next.clear( );
	}

	void clear_glow( )
	{
		std::lock_guard lock( g_glow_mutex );
		g_glow_live.clear( );
		g_glow_next.clear( );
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

	constexpr std::pair< int, int > k_bone_pairs[] = {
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

	/* ---- menu esp preview: our hidden MapPlayerPreviewPanel ( panorama.cpp ) spawns a C_CSGO_PreviewPlayer ( varj ) and the
	        ui/buy_menu camera cam_loadoutmenu_ct into the client entity list. bones + camera snapshot = esp lands on the agent ---- */
	constexpr char k_preview_model[]  = "tm_professional_varj";
	constexpr char k_preview_camera[] = "cam_loadoutmenu_ct";

	struct preview_offsets_t {
		std::uint32_t identity = 0, name = 0, node = 0, model_state = 0, model_name = 0, abs_origin = 0, abs_rotation = 0, fov = 0, vfov = 0;
	};

	struct preview_node_t {
		Vector3D origin{ }, angles{ };
		Vector3D bones[ BONE_ANKLE_R + 1 ]{ };
	};

	std::mutex g_preview_mutex;
	n_esp::preview_agent_t g_preview{ };
	std::uint64_t g_preview_stamp = 0;

	const preview_offsets_t* preview_offsets( )
	{
		static preview_offsets_t o{ };
		static int state = 0; // 0 = unresolved, 1 = ok, 2 = missing
		if ( state == 0 ) {
			o.identity     = SchemaManager::FindOffsetIn( "CEntityInstance", "m_pEntity" );
			o.name         = SchemaManager::FindOffsetIn( "CEntityIdentity", "m_name" );
			o.node         = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_pGameSceneNode" );
			o.model_state  = SchemaManager::FindOffsetIn( "CSkeletonInstance", "m_modelState" );
			o.model_name   = SchemaManager::FindOffsetIn( "CModelState", "m_ModelName" );
			o.abs_origin   = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_vecAbsOrigin" );
			o.abs_rotation = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_angAbsRotation" );
			o.fov          = SchemaManager::FindOffsetIn( "C_PointCamera", "m_FOV" );
			o.vfov         = SchemaManager::FindOffsetIn( "C_PointCameraVFOV", "m_flVerticalFOV" );
			const bool ok  = o.identity && o.name && o.node && o.model_state && o.model_name && o.abs_origin && o.abs_rotation && o.fov;
			state          = ok ? 1 : 2;
			if ( !ok )
				MESSAGE_ERROR( "[esp] preview: schema missing ( identity %u name %u node %u state %u model %u origin %u rot %u fov %u ), esp stays on the outline pose",
				               o.identity, o.name, o.node, o.model_state, o.model_name, o.abs_origin, o.abs_rotation, o.fov );
		}
		return state == 1 ? &o : nullptr;
	}

	// *( *( base + ptr_off ) + str_off ) as a c string
	bool seh_read_name( const std::uintptr_t base, const std::uint32_t ptr_off, const std::uint32_t str_off, char* out, const std::size_t size )
	{
		out[ 0 ] = 0;
		__try {
			const std::uintptr_t holder = *reinterpret_cast< const std::uintptr_t* >( base + ptr_off );
			if ( !holder )
				return false;
			const char* const str = *reinterpret_cast< const char* const* >( holder + str_off );
			if ( !str )
				return false;
			std::size_t i = 0;
			for ( ; i + 1 < size && str[ i ]; ++i )
				out[ i ] = str[ i ];
			out[ i ] = 0;
			return i > 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			out[ 0 ] = 0;
			return false;
		}
	}

	float seh_read_float( const std::uintptr_t where )
	{
		__try {
			return *reinterpret_cast< const float* >( where );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0.f;
		}
	}

	bool seh_read_node( const std::uintptr_t entity, const preview_offsets_t& o, preview_node_t& out, const bool bones )
	{
		__try {
			const std::uintptr_t node = *reinterpret_cast< const std::uintptr_t* >( entity + o.node );
			if ( !node )
				return false;
			out.origin = *reinterpret_cast< const Vector3D* >( node + o.abs_origin );
			out.angles = *reinterpret_cast< const Vector3D* >( node + o.abs_rotation );
			if ( !bones )
				return true;
			const CBoneData* const data = reinterpret_cast< CGameSceneNode* >( node )->GetModelState( ).GetBoneData;
			if ( !data )
				return false;
			for ( int i = 0; i <= BONE_ANKLE_R; ++i )
				out.bones[ i ] = data[ i ].position;
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* which agent is which panel's ( panorama.cpp ): the twin panel spawns only after vis is paired, so the next new agent = occ.
	   stale = agents alive when the panel set was rebuilt ( old root's copy, a menu vanity varj ), never paired */
	struct preview_pair_t {
		std::uintptr_t vis = 0, occ = 0;
		std::uint32_t gen  = 0;
		std::uintptr_t stale[ 8 ]{ };
		int n_stale = 0;
	} g_pair{ };
	std::atomic< std::uint32_t > g_paired_gen{ 0 };
	std::atomic< std::uint32_t > g_twin_serial{ 0 }; // +1 each time a twin gets paired

	bool holds_entity( const std::uintptr_t* list, const int n, const std::uintptr_t entity )
	{
		for ( int i = 0; i < n; ++i )
			if ( list[ i ] == entity )
				return true;
		return false;
	}

	void pair_preview_agents( const std::uintptr_t* agents, const int n_agents )
	{
		const std::uint32_t gen = n_view::esp_preview_generation( );
		if ( gen != g_pair.gen ) {
			g_pair     = { };
			g_pair.gen = gen;
			for ( int a = 0; a < n_agents; ++a )
				g_pair.stale[ g_pair.n_stale++ ] = agents[ a ];
		}
		int keep = 0;
		for ( int i = 0; i < g_pair.n_stale; ++i )
			if ( holds_entity( agents, n_agents, g_pair.stale[ i ] ) )
				g_pair.stale[ keep++ ] = g_pair.stale[ i ];
		g_pair.n_stale = keep;
		if ( !holds_entity( agents, n_agents, g_pair.vis ) )
			g_pair.vis = 0;
		if ( !holds_entity( agents, n_agents, g_pair.occ ) )
			g_pair.occ = 0;

		const std::uintptr_t was_vis = g_pair.vis, was_occ = g_pair.occ;
		for ( int a = 0; a < n_agents; ++a ) {
			const std::uintptr_t agent = agents[ a ];
			if ( agent == g_pair.vis || agent == g_pair.occ || holds_entity( g_pair.stale, g_pair.n_stale, agent ) )
				continue;
			if ( !g_pair.vis )
				g_pair.vis = agent;
			else if ( !g_pair.occ )
				g_pair.occ = agent;
		}
		g_paired_gen.store( g_pair.vis ? gen : 0, std::memory_order_relaxed );
		if ( g_pair.occ && g_pair.occ != was_occ )
			g_twin_serial.fetch_add( 1, std::memory_order_relaxed );
		if ( g_pair.vis != was_vis || g_pair.occ != was_occ )
			MESSAGE_INFO( "[esp] preview pair gen %u: vis %p occ %p ( agents %d stale %d )", gen, reinterpret_cast< void* >( g_pair.vis ),
			              reinterpret_cast< void* >( g_pair.occ ), n_agents, g_pair.n_stale );
	}

	float glow_pulse_alpha( )
	{
		if ( !GET_VARIABLE( g_variables.m_glow_pulse, bool ) )
			return 1.f;
		const float spd   = GET_VARIABLE( g_variables.m_glow_pulse_speed, float );
		const float min_p = GET_VARIABLE( g_variables.m_glow_pulse_min, float ) / 100.f;
		const float t     = 0.5f + 0.5f * std::sin( now_seconds( ) * spd * 6.2831853f );
		return min_p + ( 1.f - min_p ) * t;
	}

	// game thread, menu open only: find our agent + the camera nearest it, publish for the render thread
	void update_preview( )
	{
		if ( !g_menu.m_opened ) {
			n_materials::chams_set_preview( -1, -1 );
			return;
		}
		const preview_offsets_t* const o = preview_offsets( );
		if ( !o )
			return;

		struct camera_t {
			std::uintptr_t entity;
			Vector3D origin, angles;
			float fov;
		};
		camera_t cameras[ 8 ]{ };
		std::uintptr_t agents[ 8 ]{ };
		Vector3D agent_origins[ 8 ]{ };
		int n_cameras = 0, n_agents = 0;
		char name[ 128 ];

		for ( const auto& entry : Cache::GetEntitiesFromCache( ) ) {
			if ( !entry.pBaseEntity )
				continue;
			const CSchemaClassBinding* const binding = entry.pBaseEntity->GetSchemaClassBinding( );
			const char* const cls                    = binding ? binding->szName : nullptr;
			if ( !cls )
				continue;
			const auto entity = reinterpret_cast< std::uintptr_t >( entry.pBaseEntity );
			preview_node_t node{ };

			if ( n_cameras < 8 && std::strncmp( cls, "C_PointCamera", 13 ) == 0 ) {
				if ( !seh_read_name( entity, o->identity, o->name, name, sizeof( name ) ) || std::strcmp( name, k_preview_camera ) != 0 )
					continue;
				if ( !seh_read_node( entity, *o, node, false ) )
					continue;
				float fov = seh_read_float( entity + o->fov );
				if ( o->vfov && std::strcmp( cls, "C_PointCameraVFOV" ) == 0 ) {
					const float vertical = seh_read_float( entity + o->vfov );
					if ( vertical > 1.f )
						fov = vertical;
				}
				cameras[ n_cameras++ ] = { entity, node.origin, node.angles, fov };
			} else if ( n_agents < 8 && std::strncmp( cls, "C_CSGO_PreviewPlayer", 20 ) == 0 ) {
				if ( !seh_read_name( entity, o->node, o->model_state + o->model_name, name, sizeof( name ) ) ||
				     !std::strstr( name, k_preview_model ) )
					continue;
				if ( !seh_read_node( entity, *o, node, false ) )
					continue;
				agent_origins[ n_agents ] = node.origin;
				agents[ n_agents++ ]      = entity;
			}
		}

		pair_preview_agents( agents, n_agents );
		const auto index_of = [ ]( const std::uintptr_t entity ) {
			return entity ? EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( entity ) ) : -1;
		};
		n_materials::chams_set_preview( index_of( g_pair.vis ), index_of( g_pair.occ ) );

		/* glow on the pair: visible colour left of the split, occluded colour on the twin */
		const bool glow_on     = GET_VARIABLE( g_variables.m_glow_enable, bool );
		const float glow_alpha = glow_on ? glow_pulse_alpha( ) : 0.f;
		apply_glow( reinterpret_cast< C_BaseEntity* >( g_pair.vis ), glow_on, GET_VARIABLE( g_variables.m_glow_vis_color, c_color ), glow_alpha );
		apply_glow( reinterpret_cast< C_BaseEntity* >( g_pair.occ ), glow_on, GET_VARIABLE( g_variables.m_glow_invis_color, c_color ), glow_alpha );

		int best_agent = -1, best_camera = -1;
		float best_dist = FLT_MAX;
		for ( int a = 0; a < n_agents; ++a ) {
			if ( agents[ a ] != g_pair.vis )
				continue;
			for ( int c = 0; c < n_cameras; ++c ) {
				const float dist = ( cameras[ c ].origin - agent_origins[ a ] ).Length( );
				if ( dist < best_dist ) {
					best_dist   = dist;
					best_agent  = a;
					best_camera = c;
				}
			}
		}

		static std::uintptr_t s_logged_agent = 1, s_logged_camera = 1;
		const std::uintptr_t agent_entity  = best_agent >= 0 ? agents[ best_agent ] : 0;
		const std::uintptr_t camera_entity = best_camera >= 0 ? cameras[ best_camera ].entity : 0;
		const float fov                    = best_camera >= 0 ? cameras[ best_camera ].fov : 0.f;
		if ( agent_entity != s_logged_agent || camera_entity != s_logged_camera ) {
			s_logged_agent  = agent_entity;
			s_logged_camera = camera_entity;
			MESSAGE_INFO( "[esp] preview agent %p index %d twin index %d cam %p fov %.1f dist %.1f ( agents %d cams %d )",
			              reinterpret_cast< void* >( agent_entity ), index_of( g_pair.vis ), index_of( g_pair.occ ),
			              reinterpret_cast< void* >( camera_entity ), fov, best_agent >= 0 ? best_dist : 0.f, n_agents, n_cameras );
		}
		if ( !agent_entity || fov < 1.f || fov > 170.f )
			return;

		preview_node_t agent{ };
		if ( !seh_read_node( agent_entity, *o, agent, true ) )
			return;
		const Vector3D head = agent.bones[ BONE_HEAD_0 ];
		if ( head.IsZero( ) || ( head - agent.origin ).Length( ) > 150.f )
			return; // bones not set up yet

		constexpr float k_rad = 3.14159265358979323846f / 180.f;
		const camera_t& cam   = cameras[ best_camera ];
		const float sp = std::sin( cam.angles.x * k_rad ), cp = std::cos( cam.angles.x * k_rad );
		const float sy = std::sin( cam.angles.y * k_rad ), cy = std::cos( cam.angles.y * k_rad );
		const float sr = std::sin( cam.angles.z * k_rad ), cr = std::cos( cam.angles.z * k_rad );

		n_esp::preview_agent_t snap;
		snap.cam_origin   = cam.origin;
		snap.cam_forward  = Vector3D( cp * cy, cp * sy, -sp );
		snap.cam_right    = Vector3D( -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp );
		snap.cam_up       = Vector3D( cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp );
		snap.tan_half_fov = std::tan( cam.fov * 0.5f * k_rad );
		snap.head         = head;
		snap.frame        = angle_matrix( Vector3D( 0.f, agent.angles.y, 0.f ), agent.origin );
		angle_vectors( Vector3D( 0.f, agent.angles.y, 0.f ), &snap.forward );
		snap.edges.reserve( std::size( k_bone_pairs ) );
		for ( const auto& [ c, p ] : k_bone_pairs ) {
			n_esp::esp_skeleton_edge_t e;
			e.child      = c;
			e.parent     = p;
			e.child_pos  = agent.bones[ c ];
			e.parent_pos = agent.bones[ p ];
			snap.edges.push_back( e );
		}

		std::lock_guard lock( g_preview_mutex );
		g_preview       = std::move( snap );
		g_preview_stamp = GetTickCount64( );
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
				const float glow_alpha = alpha * glow_pulse_alpha( );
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

void n_esp::reapply_glow( void* prop )
{
	static std::uint64_t calls = 0, overrides = 0;
	static ULONGLONG last_log  = 0;
	std::lock_guard lock( g_glow_mutex );
	const auto it = g_glow_live.find( static_cast< std::uint8_t* >( prop ) );
	if ( it == g_glow_live.end( ) )
		return;
	const glow_offsets_t& o = glow_offsets( );
	++calls;
	if ( seh_glow_differs( it->first, o.color, o.glowing, it->second.enable, it->second.rgba ) ) {
		++overrides;
		seh_write_glow( it->first, o.type, o.color, o.glowing, it->second.enable, it->second.rgba );
	}
	const ULONGLONG now = GetTickCount64( );
	if ( now - last_log > 3000 && calls ) {
		last_log = now;
		MESSAGE_INFO( "[glow] hook calls %llu, game overrode %llu, thread %lu", calls, overrides, GetCurrentThreadId( ) );
		calls = overrides = 0;
	}
}

void f_esp::shutdown( )
{
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}

void f_esp::on_frame_stage( int ) { }
void f_esp::on_override_view( CViewSetup* ) { }

std::uint32_t n_esp::preview_paired_gen( ) { return g_paired_gen.load( std::memory_order_relaxed ); }
std::uint32_t n_esp::preview_twin_serial( ) { return g_twin_serial.load( std::memory_order_relaxed ); }

bool n_esp::preview_agent( preview_agent_t& out )
{
	std::lock_guard lock( g_preview_mutex );
	if ( !g_preview_stamp || GetTickCount64( ) - g_preview_stamp > 1000 )
		return false;
	out = g_preview;
	return true;
}

void f_esp::on_paint( )
{
	if ( !g_ctx.m_unloading )
		update_preview( );

	if ( g_ctx.m_unloading || !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) ) {
		clear_glow( );
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	C_CSPlayerPawn* local_pawn       = C_CSPlayerPawn::GetLocalPlayer( );
	CCSPlayerController* local_ctrl  = CCSPlayerController::GetLocalPlayer( );
	if ( !local_pawn ) {
		clear_glow( );
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	const auto entities = Cache::GetEntitiesFromCache( );
	std::vector< n_esp::esp_draw_cmd_t > cmds;
	cmds.reserve( 256 );

	collect_players( local_pawn, local_ctrl, entities, cmds );
	collect_edicts( local_pawn, entities, cmds );
	publish_glow( );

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
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
void f_esp::on_level_shutdown( )
{
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
