#define NOMINMAX
#include "esp.h"
#include "esp_weapons.h"
#include "../hud/hud.h"
#include "../materials/materials.h"
#include "../view/view.h"
#include "../../cache/cache.h"
#include "../../config/variables.h"
#include "../../menu/menu.h"
#include "../../menu/menu_deps.h"
#include "../../utils/utils.h"
#include "../../../valve/classes/classes.h"
#include "../../../valve/functions/bone_system.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/functions/trace_manager.h"
#include "../../../valve/interfaces/global_vars.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <deque>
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

	/* ---- menu esp preview: our hidden MapPlayerPreviewPanel ( panorama.cpp ) spawns a C_CSGO_PreviewPlayer ( default T ) and the
	        ui/buy_menu camera cam_loadoutmenu_ct into the client entity list. bones + camera snapshot = esp lands on the agent ---- */
	constexpr char k_preview_model[]  = "tm_phoenix/tm_phoenix";
	constexpr char k_preview_camera[] = "cam_loadoutmenu_ct";

	struct preview_offsets_t {
		std::uint32_t identity = 0, name = 0, node = 0, model_state = 0, model_name = 0, abs_origin = 0, abs_rotation = 0, fov = 0, vfov = 0;
		std::uint32_t world_group = 0, dof_enabled = 0, dof_far_blurry = 0; // optional: twin pairing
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
			o.world_group    = SchemaManager::FindOffsetIn( "CEntityIdentity", "m_worldGroupId" );
			o.dof_enabled    = SchemaManager::FindOffsetIn( "C_PointCamera", "m_bDofEnabled" );
			o.dof_far_blurry = SchemaManager::FindOffsetIn( "C_PointCamera", "m_flDofFarBlurry" );
			MESSAGE_INFO( "[esp] preview: pairing offsets world group %u dof %u far blurry %u", o.world_group, o.dof_enabled, o.dof_far_blurry );
			const bool ok  =o.identity && o.name && o.node && o.model_state && o.model_name && o.abs_origin && o.abs_rotation && o.fov;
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

	/* which agent is which panel's ( panorama.cpp ): both spawn together, the twin panel keeps firing Alpha 254 at its agent.
	   stale = agents alive when the panel set was rebuilt ( old root's copy, a menu vanity varj ), never paired */
	/* panorama.cpp: each panel keeps SetDOFFarBlurry on its own scene's cam_loadoutmenu_ct ( map char entities are info targets,
	   the agent itself has no name to fire at ). both values far past the agent = same picture */
	constexpr float k_mark_vis = 98000.f, k_mark_twin = 99000.f;

	struct preview_camera_t {
		std::uintptr_t entity = 0;
		Vector3D origin{ }, angles{ };
		float fov = 0.f, far_blurry = 0.f;
		std::uint32_t group = 0;
		bool dof = false;
	};

	struct preview_body_t {
		std::uintptr_t entity = 0;
		Vector3D origin{ };
		std::uint32_t group = 0;
		char name[ 48 ]{ }; // log only
	};

	struct preview_pair_t {
		std::uintptr_t vis = 0, occ = 0;
		int vis_camera     = -1;
		std::uint32_t gen  = 0;
		std::uint64_t since = 0;
		std::uintptr_t stale[ 8 ]{ };
		int n_stale = 0;
		std::uint64_t logged = 0;
		// turn ( pose_preview_agents )
		std::uintptr_t seen[ 4 ]{ };
		Vector3D base_angles[ 4 ]{ }; // node m_angRotation at first sight, menu yaw turns from here
		bool has_base[ 4 ]{ };
		int n_seen = 0;
		float turned_yaw = 0.f;
		int resets = 0; // game put our angles back
	} g_pair{ };

	std::uint32_t seh_read_u32_at( const std::uintptr_t base, const std::uint32_t ptr_off, const std::uint32_t field_off )
	{
		if ( !ptr_off || !field_off )
			return 0;
		__try {
			const std::uintptr_t holder = *reinterpret_cast< const std::uintptr_t* >( base + ptr_off );
			return holder ? *reinterpret_cast< const std::uint32_t* >( holder + field_off ) : 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	std::uint32_t seh_read_u32( const std::uintptr_t where )
	{
		__try {
			return *reinterpret_cast< const std::uint32_t* >( where );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0xffffffffu;
		}
	}

	bool seh_read_bool( const std::uintptr_t where )
	{
		__try {
			return *reinterpret_cast< const bool* >( where );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	bool holds_entity( const std::uintptr_t* list, const int n, const std::uintptr_t entity )
	{
		for ( int i = 0; i < n; ++i )
			if ( list[ i ] == entity )
				return true;
		return false;
	}

	/* the agent's own scene camera: same world group when the worlds differ, else nearest */
	int camera_of( const preview_body_t& body, const preview_camera_t* cameras, const int n_cameras )
	{
		int best = -1;
		float best_dist = FLT_MAX;
		for ( int c = 0; c < n_cameras; ++c ) {
			if ( body.group && cameras[ c ].group && cameras[ c ].group != body.group )
				continue;
			const float dist = ( cameras[ c ].origin - body.origin ).Length( );
			if ( dist < best_dist ) {
				best_dist = dist;
				best      = c;
			}
		}
		return best;
	}

	void pair_preview_agents( const preview_body_t* bodies, const int n_bodies, const preview_camera_t* cameras, const int n_cameras )
	{
		std::uintptr_t live[ 8 ]{ };
		for ( int b = 0; b < n_bodies; ++b )
			live[ b ] = bodies[ b ].entity;

		const std::uint64_t now = GetTickCount64( );
		const std::uint32_t gen = n_view::esp_preview_generation( );
		if ( gen != g_pair.gen ) {
			g_pair       = { };
			g_pair.gen   = gen;
			g_pair.since = now;
			for ( int b = 0; b < n_bodies; ++b )
				g_pair.stale[ g_pair.n_stale++ ] = live[ b ];
		}
		int keep = 0;
		for ( int i = 0; i < g_pair.n_stale; ++i )
			if ( holds_entity( live, n_bodies, g_pair.stale[ i ] ) )
				g_pair.stale[ keep++ ] = g_pair.stale[ i ];
		g_pair.n_stale = keep;

		const std::uintptr_t was_vis = g_pair.vis, was_occ = g_pair.occ;
		g_pair.vis = g_pair.occ = 0;
		g_pair.vis_camera       = -1;
		int fallback = -1, fallback_camera = -1, marks = 0;
		for ( int b = 0; b < n_bodies; ++b ) {
			if ( holds_entity( g_pair.stale, g_pair.n_stale, live[ b ] ) )
				continue;
			const int c = camera_of( bodies[ b ], cameras, n_cameras );
			if ( c < 0 )
				continue;
			const float mark = cameras[ c ].far_blurry;
			if ( std::fabs( mark - k_mark_vis ) < 1.f && !g_pair.vis ) {
				g_pair.vis        = live[ b ];
				g_pair.vis_camera = c;
				++marks;
			} else if ( std::fabs( mark - k_mark_twin ) < 1.f && !g_pair.occ ) {
				g_pair.occ = live[ b ];
				++marks;
			} else if ( fallback < 0 ) {
				fallback        = b;
				fallback_camera = c;
			}
		}
		/* marks missing ( FireEntityInput gone? ): keep esp on an agent, the twin stays unknown */
		if ( !g_pair.vis && !marks && fallback >= 0 && now - g_pair.since > 3000 ) {
			g_pair.vis        = live[ fallback ];
			g_pair.vis_camera = fallback_camera;
		}

		/* log on change, and every 10 s while not fully marked */
		if ( g_pair.vis == was_vis && g_pair.occ == was_occ && ( marks == 2 || now - g_pair.logged < 10000 ) )
			return;
		g_pair.logged = now;
		MESSAGE_INFO( "[esp] preview pair gen %u: vis %p occ %p ( bodies %d stale %d cams %d marks %d )", gen, reinterpret_cast< void* >( g_pair.vis ),
		              reinterpret_cast< void* >( g_pair.occ ), n_bodies, g_pair.n_stale, n_cameras, marks );
		for ( int b = 0; b < n_bodies; ++b )
			MESSAGE_INFO( "[esp]   body %p '%s' group %u at %.1f %.1f %.1f%s", reinterpret_cast< void* >( live[ b ] ), bodies[ b ].name, bodies[ b ].group,
			              bodies[ b ].origin.x, bodies[ b ].origin.y, bodies[ b ].origin.z,
			              holds_entity( g_pair.stale, g_pair.n_stale, live[ b ] ) ? " stale" : "" );
		for ( int c = 0; c < n_cameras; ++c )
			MESSAGE_INFO( "[esp]   cam %p group %u at %.1f %.1f %.1f fov %.1f dof %d far blurry %.1f", reinterpret_cast< void* >( cameras[ c ].entity ),
			              cameras[ c ].group, cameras[ c ].origin.x, cameras[ c ].origin.y, cameras[ c ].origin.z, cameras[ c ].fov, cameras[ c ].dof,
			              cameras[ c ].far_blurry );
	}

	/* sun.cpp write_angles: m_angRotation, then node vfunc 25 ( node, relatch ) rebuilds node-to-world like a network update */
	std::uint32_t node_angles_offset( )
	{
		static const std::uint32_t offset = SchemaManager::GetOffset( "CGameSceneNode", "m_angRotation" );
		return offset;
	}

	bool seh_node_angles( const std::uintptr_t entity, Vector3D* read, const Vector3D* write )
	{
		const std::uint32_t offset = node_angles_offset( );
		if ( !offset )
			return false;
		__try {
			CGameSceneNode* const node = reinterpret_cast< C_BaseEntity* >( entity )->GetSceneNode( );
			if ( !node )
				return false;
			auto* const angles = reinterpret_cast< Vector3D* >( reinterpret_cast< std::uintptr_t >( node ) + offset );
			if ( read )
				*read = *angles;
			if ( write ) {
				*angles = *write;
				Utils::Memory::CallVMT< void >( node, 25, true );
			}
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* agents keep their live animgraph ( main-menu weapon idle ); freezing it caught mid-blend / bind pose.
	   turn: MapPlayerPreviewPanel has no SetRotation ( js typeof undefined ), so the menu yaw goes onto each agent's scene node.
	   runs from FrameStageNotify: the node relatch drops the posed bones, so it must land before the frame animates. from paint
	   ( OnClientOutput, after the anim update ) the frame rendered bind pose = t-pose flicker while turning */
	constexpr std::uint64_t k_fsn_quiet_ms    = 250;
	std::uint64_t g_preview_fsn_ms = 0; // last FrameStageNotify pose pass; quiet = paint poses instead
	bool g_preview_frame_start     = false; // paint done: next FrameStageNotify call opens the next frame

	void pose_preview_agents( const int stage )
	{
		const float yaw      = n_view::esp_preview_yaw( );
		const bool yaw_moved = yaw != g_pair.turned_yaw;
		if ( yaw_moved )
			g_pair.turned_yaw = yaw;

		for ( const std::uintptr_t entity : { g_pair.vis, g_pair.occ } ) {
			if ( !entity )
				continue;
			int slot = 0;
			while ( slot < g_pair.n_seen && g_pair.seen[ slot ] != entity )
				++slot;
			if ( slot == g_pair.n_seen ) {
				if ( g_pair.n_seen >= 4 )
					continue;
				g_pair.seen[ slot ] = entity;
				++g_pair.n_seen;
			}

			if ( !g_pair.has_base[ slot ] )
				g_pair.has_base[ slot ] = seh_node_angles( entity, &g_pair.base_angles[ slot ], nullptr );
			if ( g_pair.has_base[ slot ] ) {
				const Vector3D& base = g_pair.base_angles[ slot ];
				const Vector3D wanted( base.x, std::remainder( base.y + yaw, 360.f ), base.z );
				Vector3D current{ };
				if ( seh_node_angles( entity, &current, nullptr ) && std::fabs( std::remainder( current.y - wanted.y, 360.f ) ) > 0.01f ) {
					seh_node_angles( entity, nullptr, &wanted );
					static int s_stage_logged = 0;
					if ( s_stage_logged++ < 8 )
						MESSAGE_INFO( "[esp] preview turn written at stage %d ( -1 = paint fallback, t-pose flicker )", stage );
					if ( !yaw_moved && ++g_pair.resets % 64 == 1 )
						MESSAGE_INFO( "[esp] preview turn: game reset agent %p yaw to %.1f ( wanted %.1f ), %d resets", reinterpret_cast< void* >( entity ),
						              current.y, wanted.y, g_pair.resets );
				}
			}
		}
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

	bool read_hitboxes( void* pawn, std::vector< n_esp::esp_hitbox_t >& out );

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

		preview_camera_t cameras[ 8 ]{ };
		preview_body_t bodies[ 8 ]{ };
		int n_cameras = 0, n_bodies = 0;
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
				preview_camera_t& cam = cameras[ n_cameras++ ];
				cam.entity            = entity;
				cam.origin            = node.origin;
				cam.angles            = node.angles;
				cam.fov               = fov;
				cam.group             = seh_read_u32_at( entity, o->identity, o->world_group );
				cam.dof               = o->dof_enabled && seh_read_bool( entity + o->dof_enabled );
				cam.far_blurry        = o->dof_far_blurry ? seh_read_float( entity + o->dof_far_blurry ) : 0.f;
			} else if ( n_bodies < 8 && std::strncmp( cls, "C_CSGO_PreviewPlayer", 20 ) == 0 ) {
				if ( !seh_read_name( entity, o->node, o->model_state + o->model_name, name, sizeof( name ) ) )
					continue;
				/* plain default T only: tm_phoenix_variant* share the prefix */
				const char* const hit = std::strstr( name, k_preview_model );
				if ( !hit || hit[ sizeof( k_preview_model ) - 1 ] == '_' )
					continue;
				if ( !seh_read_node( entity, *o, node, false ) )
					continue;
				preview_body_t& body = bodies[ n_bodies++ ];
				body.entity          = entity;
				body.origin          = node.origin;
				body.group           = seh_read_u32_at( entity, o->identity, o->world_group );
				seh_read_name( entity, o->identity, o->name, body.name, sizeof( body.name ) );
			}
		}

		pair_preview_agents( bodies, n_bodies, cameras, n_cameras );
		if ( GetTickCount64( ) - g_preview_fsn_ms > k_fsn_quiet_ms )
			pose_preview_agents( -1 );
		g_preview_frame_start = true;
		const auto index_of = [ ]( const std::uintptr_t entity ) {
			return entity ? EntitySystem::GetEntityIndex( reinterpret_cast< C_BaseEntity* >( entity ) ) : -1;
		};

		/* the twin's weapon has its own scene object: an enemy's gun behind a wall is not drawn either */
		const int twin_index = index_of( g_pair.occ );
		int hidden[ 4 ]{ }, n_hidden = 0;
		static const std::uint32_t owner_off = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_hOwnerEntity" );
		if ( twin_index >= 0 && owner_off ) {
			for ( const auto& entry : Cache::GetEntitiesFromCache( ) ) {
				if ( n_hidden >= 4 )
					break;
				const auto entity = reinterpret_cast< std::uintptr_t >( entry.pBaseEntity );
				if ( !entity || entity == g_pair.occ )
					continue;
				const std::uint32_t owner = seh_read_u32( entity + owner_off );
				if ( owner != 0xffffffffu && static_cast< int >( owner & 0x7fff ) == twin_index )
					hidden[ n_hidden++ ] = index_of( entity );
			}
		}
		static int s_logged_hidden = -1;
		if ( n_hidden != s_logged_hidden ) {
			s_logged_hidden = n_hidden;
			MESSAGE_INFO( "[esp] preview twin %d owns %d hidden entities ( first %d )", twin_index, n_hidden, n_hidden ? hidden[ 0 ] : -1 );
		}
		n_materials::chams_set_preview( index_of( g_pair.vis ), twin_index, hidden, n_hidden );

		/* glow on the pair: visible colour left of the split, occluded colour on the twin */
		const bool glow_on     = GET_VARIABLE( g_variables.m_glow_enable, bool );
		const float glow_alpha = glow_on ? glow_pulse_alpha( ) : 0.f;
		apply_glow( reinterpret_cast< C_BaseEntity* >( g_pair.vis ), glow_on, GET_VARIABLE( g_variables.m_glow_vis_color, c_color ), glow_alpha );
		apply_glow( reinterpret_cast< C_BaseEntity* >( g_pair.occ ), glow_on, GET_VARIABLE( g_variables.m_glow_invis_color, c_color ), glow_alpha );

		/* esp follows the visible agent through its own scene camera */
		const int best_camera = g_pair.vis_camera;
		static std::uintptr_t s_logged_agent = 1, s_logged_camera = 1;
		const std::uintptr_t agent_entity  = g_pair.vis;
		const std::uintptr_t camera_entity = best_camera >= 0 ? cameras[ best_camera ].entity : 0;
		const float fov                    = best_camera >= 0 ? cameras[ best_camera ].fov : 0.f;
		if ( agent_entity != s_logged_agent || camera_entity != s_logged_camera ) {
			s_logged_agent  = agent_entity;
			s_logged_camera = camera_entity;
			MESSAGE_INFO( "[esp] preview agent %p index %d twin index %d cam %p fov %.1f ( bodies %d cams %d )", reinterpret_cast< void* >( agent_entity ),
			              index_of( g_pair.vis ), index_of( g_pair.occ ), reinterpret_cast< void* >( camera_entity ), fov, n_bodies, n_cameras );
		}
		if ( !agent_entity || fov < 1.f || fov > 170.f )
			return;

		preview_node_t agent{ };
		if ( !seh_read_node( agent_entity, *o, agent, true ) )
			return;
		const Vector3D head = agent.bones[ BONE_HEAD_0 ];
		if ( head.IsZero( ) || ( head - agent.origin ).Length( ) > 150.f )
			return; // bones not set up yet

		const preview_camera_t& cam = cameras[ best_camera ];
		const std::uint64_t now_ms  = GetTickCount64( );

		/* turn proof: SetRotation moves the agent ( node yaw / bones ) or the camera; neither moving = esp can't follow */
		static float s_logged_yaw     = 0.f;
		static std::uint64_t s_turn_ms = 0;
		const float menu_yaw          = n_view::esp_preview_yaw( );
		if ( menu_yaw != s_logged_yaw && now_ms - s_turn_ms > 500 ) {
			s_logged_yaw = menu_yaw;
			s_turn_ms    = now_ms;
			MESSAGE_INFO( "[esp] preview turn: menu yaw %.1f agent yaw %.1f head %.1f %.1f %.1f cam %.1f %.1f %.1f ang %.1f %.1f", menu_yaw, agent.angles.y,
			              head.x, head.y, head.z, cam.origin.x, cam.origin.y, cam.origin.z, cam.angles.x, cam.angles.y );
		}

		constexpr float k_rad = 3.14159265358979323846f / 180.f;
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
		if ( GET_VARIABLE( g_variables.m_players_hitboxes, bool ) )
			read_hitboxes( reinterpret_cast< void* >( agent_entity ), snap.hitboxes );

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

	/* ---- hitboxes: client.dll C_BaseEntity::GetHitboxSet ( ent, set ) + HitboxToWorldTransforms ( ent, set, Transform_t[ max ], max ) -> count,
	        one bone transform per CHitbox ( stride 0x70, bone by hash at +0x34 ), checked by disasm 12-06 ---- */
	using fn_get_hitbox_set_t  = CHitboxSet*( __fastcall* )( void*, std::uint32_t );
	using fn_hitbox_to_world_t = int( __fastcall* )( void*, CHitboxSet*, Transform_t*, int );

	struct hitbox_fns_t {
		fn_get_hitbox_set_t get_set   = nullptr;
		fn_hitbox_to_world_t to_world = nullptr;
	};

	const hitbox_fns_t& hitbox_fns( )
	{
		static const hitbox_fns_t f = [ ] {
			hitbox_fns_t r;
			r.get_set  = reinterpret_cast< fn_get_hitbox_set_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 8B DA 48 8B F9 E8 ? ? ? ? 48 8B F0" ) );
			r.to_world = reinterpret_cast< fn_hitbox_to_world_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 41 8B F1" ) );
			MESSAGE_INFO( "[esp] hitbox fns get_set %p to_world %p", r.get_set, r.to_world );
			return r;
		}( );
		return f;
	}

	constexpr int k_max_hitboxes = 32;

	int seh_read_hitboxes( const hitbox_fns_t& f, void* pawn, Transform_t* xf, CHitbox* boxes )
	{
		__try {
			CHitboxSet* const set = f.get_set( pawn, 0 );
			if ( !set || !set->Hitboxes.data || set->Hitboxes.size <= 0 )
				return 0;
			int n = f.to_world( pawn, set, xf, k_max_hitboxes );
			n     = ( std::min )( n, ( std::min )( set->Hitboxes.size, k_max_hitboxes ) );
			if ( n <= 0 )
				return 0;
			std::memcpy( boxes, set->Hitboxes.data, sizeof( CHitbox ) * static_cast< std::size_t >( n ) );
			return n;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	bool seh_streq( const char* a, const char* b )
	{
		__try {
			return a && std::strcmp( a, b ) == 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	void seh_copy_name( const char* src, char ( &dst )[ 64 ] )
	{
		__try {
			if ( src )
				strncpy_s( dst, src, _TRUNCATE );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	using hitbox_shape_t = n_esp::esp_hitbox_t;

	bool read_hitboxes( void* pawn, std::vector< hitbox_shape_t >& out )
	{
		const hitbox_fns_t& f = hitbox_fns( );
		if ( !pawn || !f.get_set || !f.to_world )
			return false;

		Transform_t xf[ k_max_hitboxes ];
		CHitbox boxes[ k_max_hitboxes ];
		const int n = seh_read_hitboxes( f, pawn, xf, boxes );

		out.clear( );
		out.reserve( static_cast< std::size_t >( n ) );
		for ( int i = 0; i < n; ++i ) {
			hitbox_shape_t s;
			s.frame  = xf[ i ].ToMatrix3x4( );
			s.radius = boxes[ i ].Radius;
			s.mins   = boxes[ i ].Mins;
			s.maxs   = boxes[ i ].Maxs;
			Math::VectorTransform( s.mins, s.frame, s.a );
			Math::VectorTransform( s.maxs, s.frame, s.b );
			out.push_back( s );
		}
		return !out.empty( );
	}

	/* projected radius of a world sphere: offset sideways ( perpendicular to the view ray ) and measure on screen */
	bool screen_radius( const Vector3D& eye, const Vector3D& p, const float r, const Vector2D& p2, float& out, const n_esp::w2s_fn& w2s )
	{
		const Vector3D d = p - eye;
		Vector3D side( d.y, -d.x, 0.f ); // d x up
		const float len = side.Length( );
		side            = len > 0.001f ? side / len : Vector3D( 1.f, 0.f, 0.f );
		Vector2D e{ };
		if ( !w2s( p + side * r, e ) )
			return false;
		out = std::hypot( e.x - p2.x, e.y - p2.y );
		return true;
	}

	void push_capsule( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& eye, const hitbox_shape_t& s, const std::uint32_t col, const float thick,
	                   const n_esp::w2s_fn& w2s )
	{
		Vector2D a2{ }, b2{ };
		float ra = 0.f, rb = 0.f;
		if ( !w2s( s.a, a2 ) || !w2s( s.b, b2 ) || !screen_radius( eye, s.a, s.radius, a2, ra, w2s ) || !screen_radius( eye, s.b, s.radius, b2, rb, w2s ) )
			return;

		const float dx = b2.x - a2.x, dy = b2.y - a2.y;
		const float len = std::hypot( dx, dy );
		if ( len < 1.f ) {
			n_esp::esp_draw_cmd_t c;
			c.type      = n_esp::e_cmd_type::circle;
			c.p1        = ImVec2( a2.x, a2.y );
			c.radius    = ( std::max )( ra, rb );
			c.col1      = col;
			c.thickness = thick;
			out.push_back( c );
			return;
		}

		const float ux = dx / len, uy = dy / len, nx = -uy, ny = ux;
		n_esp::push_line( out, ImVec2( a2.x + nx * ra, a2.y + ny * ra ), ImVec2( b2.x + nx * rb, b2.y + ny * rb ), col, thick );
		n_esp::push_line( out, ImVec2( a2.x - nx * ra, a2.y - ny * ra ), ImVec2( b2.x - nx * rb, b2.y - ny * rb ), col, thick );

		/* half circles from +n to -n, bulging away from the other end */
		constexpr int k_seg = 8;
		const auto arc = [ & ]( const Vector2D& c, const float r, const float dir ) {
			ImVec2 prev( c.x + nx * r, c.y + ny * r );
			for ( int k = 1; k <= k_seg; ++k ) {
				const float t  = 3.14159265f * static_cast< float >( k ) / k_seg;
				const float cs = std::cos( t ), sn = std::sin( t ) * dir;
				const ImVec2 p( c.x + ( nx * cs + ux * sn ) * r, c.y + ( ny * cs + uy * sn ) * r );
				n_esp::push_line( out, prev, p, col, thick );
				prev = p;
			}
		};
		arc( b2, rb, 1.f );
		arc( a2, ra, -1.f );
	}

	void push_hitbox_box( std::vector< n_esp::esp_draw_cmd_t >& out, const hitbox_shape_t& s, const std::uint32_t col, const float thick, const n_esp::w2s_fn& w2s )
	{
		ImVec2 p[ 8 ];
		for ( int i = 0; i < 8; ++i ) {
			const Vector3D local( i & 1 ? s.maxs.x : s.mins.x, i & 2 ? s.maxs.y : s.mins.y, i & 4 ? s.maxs.z : s.mins.z );
			Vector3D world{ };
			Math::VectorTransform( local, s.frame, world );
			Vector2D sp{ };
			if ( !w2s( world, sp ) )
				return;
			p[ i ] = ImVec2( sp.x, sp.y );
		}
		constexpr int k_edges[ 12 ][ 2 ] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
		for ( const auto& e : k_edges )
			n_esp::push_line( out, p[ e[ 0 ] ], p[ e[ 1 ] ], col, thick );
	}

	void push_hitboxes( std::vector< n_esp::esp_draw_cmd_t >& out, const Vector3D& eye, const std::vector< hitbox_shape_t >& shapes, const float alpha,
	                    const n_esp::w2s_fn& w2s = w2s_live )
	{
		const std::uint32_t col = GET_VARIABLE( g_variables.m_players_hitboxes_color, c_color ).get_u32( alpha );
		const float thick       = GET_VARIABLE( g_variables.m_players_hitboxes_thickness, float );
		for ( const auto& s : shapes ) {
			if ( s.radius > 0.f )
				push_capsule( out, eye, s, col, thick, w2s );
			else
				push_hitbox_box( out, s, col, thick, w2s );
		}
	}

	/* on hit mode: snapshot at player_hurt ( game thread, same as on_paint ) */
	struct hit_snapshot_t {
		std::vector< hitbox_shape_t > shapes = { };
		float time                           = 0.f;
	};
	std::vector< hit_snapshot_t > g_hit_snapshots;

	void draw_hit_snapshots( const Vector3D& eye, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const float duration = ( std::max )( GET_VARIABLE( g_variables.m_players_hitboxes_duration, float ), 0.1f );
		const float now      = now_seconds( );
		std::erase_if( g_hit_snapshots, [ & ]( const hit_snapshot_t& s ) { return now - s.time > duration; } );
		const float fade = duration * 0.25f;
		for ( const auto& s : g_hit_snapshots )
			push_hitboxes( out, eye, s.shapes, std::clamp( ( duration - ( now - s.time ) ) / fade, 0.f, 1.f ) );
	}

	/* body thickness at a bone, fraction of the torso radius */
	float inner_glow_bone_radius( const int bone )
	{
		switch ( bone ) {
		case BONE_HEAD_0: return 0.75f;
		case BONE_NECK_0: return 0.45f;
		case BONE_SPINE_3: return 0.95f;
		case BONE_SPINE_2: return 1.f;
		case BONE_SPINE_1: return 0.95f;
		case BONE_SPINE_0:
		case BONE_PELVIS: return 0.9f;
		case BONE_CLAVICLE_L:
		case BONE_CLAVICLE_R: return 0.55f;
		case BONE_ARM_UPPER_L:
		case BONE_ARM_UPPER_R: return 0.5f;
		case BONE_ARM_LOWER_L:
		case BONE_ARM_LOWER_R: return 0.38f;
		case BONE_HAND_L:
		case BONE_HAND_R: return 0.3f;
		case BONE_LEG_UPPER_L:
		case BONE_LEG_UPPER_R: return 0.7f;
		case BONE_LEG_LOWER_L:
		case BONE_LEG_LOWER_R: return 0.5f;
		case BONE_ANKLE_L:
		case BONE_ANKLE_R: return 0.38f;
		default: return 0.55f;
		}
	}

	/* internal glow: body shape ( bones = tapered capsules, smooth union ) or box, lit from its edge inward. one shader quad per player,
	   so overlaps never stack. glow layout = esp.cpp k_inner_ps cbuffer */
	void push_inner_glow( std::vector< n_esp::esp_draw_cmd_t >& out, const n_esp::esp_player_t& player, const n_esp::w2s_fn& w2s = w2s_live )
	{
		constexpr int k_max_segs = 24;
		const c_color col = player.visible ? GET_VARIABLE( g_variables.m_inner_glow_vis_color, c_color ) : GET_VARIABLE( g_variables.m_inner_glow_invis_color, c_color );
		const float intensity = GET_VARIABLE( g_variables.m_inner_glow_intensity, float );

		n_esp::esp_draw_cmd_t c;
		c.type = n_esp::e_cmd_type::inner_glow;
		c.col1 = col.get_u32( std::clamp( player.alpha, 0.f, 1.f ) );

		if ( !GET_VARIABLE( g_variables.m_inner_glow_bones, bool ) ) {
			if ( player.box.width < 2.f || player.box.height < 2.f )
				return;
			const float size = GET_VARIABLE( g_variables.m_inner_glow_size, float );
			c.p1   = ImVec2( player.box.left, player.box.top );
			c.p2   = ImVec2( player.box.right, player.box.bottom );
			c.glow = { ImVec4( 0.f, 1.f, ( std::max )( size / 3.f, 0.5f ), 0.f ), ImVec4( 0.f, intensity, 0.f, 0.f ), ImVec4( c.p1.x, c.p1.y, c.p2.x, c.p2.y ) };
			out.push_back( std::move( c ) );
			return;
		}

		// px per unit from the hull ( crouch shrinks both ), 100% = natural 7u torso radius
		const float hull_h = player.has_obb ? player.obb_maxs.z - player.obb_mins.z : 72.f;
		const float torso  = player.box.height / ( std::max )( hull_h, 1.f ) * 7.f * GET_VARIABLE( g_variables.m_inner_glow_bone_width, float ) / 100.f;
		if ( torso < 0.75f || player.skeleton_edges.empty( ) )
			return;

		c.glow.reserve( 2 + 2 * k_max_segs );
		c.glow.resize( 2 );
		float l = FLT_MAX, t = FLT_MAX, r = -FLT_MAX, b = -FLT_MAX;
		for ( const auto& e : player.skeleton_edges ) {
			Vector2D a{ }, p{ };
			if ( static_cast< int >( c.glow.size( ) ) >= 2 + 2 * k_max_segs || !w2s( e.child_pos, a ) || !w2s( e.parent_pos, p ) )
				continue;
			const float ra = torso * inner_glow_bone_radius( e.child ), rp = torso * inner_glow_bone_radius( e.parent );
			c.glow.emplace_back( a.x, a.y, p.x, p.y );
			c.glow.emplace_back( ra, rp, 0.f, 0.f );
			l = ( std::min )( { l, a.x - ra, p.x - rp } ), r = ( std::max )( { r, a.x + ra, p.x + rp } );
			t = ( std::min )( { t, a.y - ra, p.y - rp } ), b = ( std::max )( { b, a.y + ra, p.y + rp } );
		}
		const int n = ( static_cast< int >( c.glow.size( ) ) - 2 ) / 2;
		if ( n == 0 )
			return;
		c.glow[ 0 ] = ImVec4( static_cast< float >( n ), 0.f, torso * 0.45f, torso * 0.2f );
		c.glow[ 1 ] = ImVec4( 0.15f, intensity, 0.f, 0.f );
		c.p1        = ImVec2( l - 2.f, t - 2.f );
		c.p2        = ImVec2( r + 2.f, b + 2.f );
		out.push_back( std::move( c ) );
	}

	/* ---- wallbang flag: the game's own bullet walk ( velocity shared::penetration ). client 0x180883380 fills the hit list along
	        start + delta ( vectors by pointer, filter by pointer ), 0x1808859b0 then spends damage through it. tools/esp_wallbang_sig_check.py ---- */
	struct alignas( 8 ) bullet_trace_t {
		int unknown1          = 0;
		float unknown2        = 52.f;
		void* array_pointer   = nullptr;
		int capacity          = 128;
		int flags             = static_cast< int >( 0x80000000 );
		std::uint8_t elements[ 0x80 * 0x38 ]{ };
		std::uint8_t pad0[ 0x8 ]{ };
		int num_hits          = 0;
		int unknown5          = 0;
		void* hit_array       = nullptr;
		int hit_capacity      = 8;
		int hit_flags         = static_cast< int >( 0x80000000 );
		std::uint8_t hit_elements[ 0xC0 ]{ };
		Vector3D start{ }, direction{ };
		float fraction = 1.f;
		bool unknown6  = false;
		std::uint8_t pad1[ 0x4B ]{ };
	};
	static_assert( offsetof( bullet_trace_t, elements ) == 0x18 );
	static_assert( offsetof( bullet_trace_t, num_hits ) == 0x1C20 );
	static_assert( offsetof( bullet_trace_t, hit_array ) == 0x1C28 );
	static_assert( offsetof( bullet_trace_t, start ) == 0x1CF8 );
	static_assert( sizeof( bullet_trace_t ) == 0x1D60 );

	struct bullet_hit_t {
		float enter_fraction, exit_fraction, damage;
		int team;
		std::uint16_t enter_contact, exit_contact;
		std::uint8_t can_penetrate, pad[ 3 ];
	};
	static_assert( sizeof( bullet_hit_t ) == 0x18 );

	using fn_bullet_init_t  = void( __fastcall* )( bullet_trace_t*, const Vector3D*, const Vector3D*, CTraceFilter*, int, bool );
	using fn_bullet_spend_t = void( __fastcall* )( bullet_trace_t*, float, float, float, int, int, std::uintptr_t );

	struct bullet_weapon_t {
		float damage = 0.f, penetration = 0.f, range_modifier = 0.f, range = 0.f;
	};

	struct bullet_fns_t {
		fn_bullet_init_t init   = nullptr;
		fn_bullet_spend_t spend = nullptr;
	};

	const bullet_fns_t& bullet_fns( )
	{
		static const bullet_fns_t f = [ ] {
			bullet_fns_t r;
			r.init  = reinterpret_cast< fn_bullet_init_t >(
				Utils::Memory::SignatureScan( "client.dll", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 40 F2 0F 10 02" ) );
			r.spend = reinterpret_cast< fn_bullet_spend_t >( Utils::Memory::SignatureScan( "client.dll", "40 53 57 41 56 48 83 EC 50 8B 84 24" ) );
			MESSAGE_INFO( "[esp] wallbang fns init %p spend %p", r.init, r.spend );
			return r;
		}( );
		return f;
	}

	bool seh_bullet_trace( bullet_trace_t* trace, const Vector3D& start, const Vector3D& delta, CTraceFilter* filter, const bullet_weapon_t& w, const int team )
	{
		const fn_bullet_init_t init   = bullet_fns( ).init;
		const fn_bullet_spend_t spend = bullet_fns( ).spend;
		if ( !init || !spend )
			return false;
		__try {
			init( trace, &start, &delta, filter, 4, true );
			if ( trace->num_hits <= 0 )
				return false;
			spend( trace, w.damage, w.penetration, w.range_modifier, 4, team, 0 );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	/* true = the bullet reaches target_index only after going through something ( botox csgo: some hitbox hit after a wall ) */
	bool bullet_reaches_through( const bullet_trace_t& trace, const int target_index, float* damage_out = nullptr )
	{
		const auto* const hits = static_cast< const bullet_hit_t* >( trace.hit_array );
		const auto surfaces    = reinterpret_cast< std::uintptr_t >( trace.array_pointer );
		if ( !hits || !surfaces )
			return false;
		bool penetrated = false;
		__try {
			for ( int i = 0; i < trace.num_hits; ++i ) {
				const bullet_hit_t& hit = hits[ i ];
				if ( hit.damage <= 0.f )
					break;
				if ( hit.can_penetrate & 1 ) {
					penetrated = true;
					if ( hit.exit_fraction == 1.f )
						break; // stuck in the wall
					continue;
				}
				const std::uint32_t handle = *reinterpret_cast< const std::uint32_t* >( surfaces + 0x38 * ( hit.enter_contact & 0x7FFF ) + 0x2C );
				if ( static_cast< int >( handle & 0x7FFF ) == target_index ) {
					if ( damage_out )
						*damage_out = hit.damage;
					return penetrated;
				}
			}
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
		return false;
	}

	bool local_bullet_weapon( C_CSPlayerPawn* local, bullet_weapon_t& out )
	{
		static const std::uint32_t subclass = SchemaManager::GetOffset( "C_BaseEntity", "m_nSubclassID" );
		auto* const services                = local->GetWeaponServices( );
		if ( !services || !subclass || !services->GetWeaponHandle( ).IsValid( ) )
			return false;
		C_BaseEntity* const weapon = EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) );
		if ( !weapon )
			return false;
		void* const vdata = *reinterpret_cast< void** >( reinterpret_cast< std::uintptr_t >( weapon ) + subclass + 8 );
		if ( !vdata || IsBadReadPtr( vdata, 0x900 ) )
			return false;
		out.damage         = static_cast< float >( read_schema< int >( vdata, "CCSWeaponBaseVData", "m_nDamage" ) );
		out.penetration    = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flPenetration" );
		out.range_modifier = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flRangeModifier" );
		out.range          = read_schema< float >( vdata, "CCSWeaponBaseVData", "m_flRange" );
		return out.damage > 0.f && out.penetration > 0.f && out.range > 0.f; // knives / grenades / taser = no
	}

	/* once per tick per player ( botox csgo m_wallbang cache ) */
	bool wallbangable( C_CSPlayerPawn* local, const Vector3D& eye, const int target_index, const Vector3D* points, const int n_points )
	{
		struct cache_t {
			int tick    = -1;
			bool result = false;
		};
		static std::unordered_map< int, cache_t > cache;
		cache_t& c     = cache[ target_index ];
		const int tick = GlobalVars::GetTickCount( );
		if ( c.tick == tick )
			return c.result;
		c.tick   = tick;
		c.result = false;

		bullet_weapon_t weapon{ };
		if ( !local_bullet_weapon( local, weapon ) )
			return false;

		// ponytail: lists that outgrow 128 surfaces / 8 hits move to the heap and leak here ( donor too ); free via the game's own call if it shows up
		static bullet_trace_t trace{ }; // 7.5 KB, game thread only
		const int team = local->GetTeamNum( );
		for ( int i = 0; i < n_points; ++i ) {
			const Vector3D dir = ( points[ i ] - eye ).Normalize( );
			const Vector3D delta = dir * weapon.range;
			CTraceFilter filter{ local, 0x1C300B, 3, 15 };
			trace               = { };
			trace.array_pointer = trace.elements;
			trace.hit_array     = trace.hit_elements;
			if ( seh_bullet_trace( &trace, eye, delta, &filter, weapon, team ) && bullet_reaches_through( trace, target_index ) )
				return c.result = true;
		}
		return false;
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

		const bool hitboxes_on   = esp_on && GET_VARIABLE( g_variables.m_players_hitboxes, bool );
		const bool hitboxes_live = hitboxes_on && GET_VARIABLE( g_variables.m_players_hitboxes_mode, int ) == 0;
		if ( hitboxes_on && !hitboxes_live )
			draw_hit_snapshots( local_eye, out );
		std::vector< hitbox_shape_t > shapes;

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

			const auto& flag_list = GET_VARIABLE( g_variables.m_player_flags, std::vector< bool > );
			if ( GET_VARIABLE( g_variables.m_players_flags, bool ) && player_flag_wallbangable < static_cast< int >( flag_list.size( ) ) &&
			     flag_list[ player_flag_wallbangable ] && local_pawn->GetHealth( ) > 0 ) {
				Vector3D points[ 3 ] = { head_pos, head_pos, head_pos };
				int n_points         = 1;
				for ( const auto& e : player.skeleton_edges ) {
					if ( e.child == BONE_SPINE_2 )
						points[ n_points++ ] = e.child_pos;
					else if ( e.parent == BONE_PELVIS && e.child == BONE_SPINE_0 )
						points[ n_points++ ] = e.parent_pos;
					if ( n_points == 3 )
						break;
				}
				player.flags[ player_flag_wallbangable ] = wallbangable( local_pawn, local_eye, pawn_handle.GetEntryIndex( ), points, n_points );
			}

			// Line of sight
			const Vector3D eye_ang = read_schema< Vector3D >( pawn, "C_CSPlayerPawn", "m_angEyeAngles" );
			Vector3D fwd{ };
			angle_vectors( eye_ang, &fwd );
			player.has_los   = true;
			player.los_start = head_pos;
			player.los_end   = head_pos + fwd * 120.f;

			if ( GET_VARIABLE( g_variables.m_inner_glow, bool ) )
				push_inner_glow( out, player );
			if ( hitboxes_live && read_hitboxes( pawn, shapes ) )
				push_hitboxes( out, local_eye, shapes, alpha );

			n_esp::draw_player( player, w2s_live, out );
		}
	}

	void collect_edicts( C_CSPlayerPawn* local_pawn, const std::vector< Cache::Entities >& entities, std::vector< n_esp::esp_draw_cmd_t >& out )
	{
		const bool want_weapons  = GET_VARIABLE( g_variables.m_dropped_weapons, bool );
		const bool want_bomb     = GET_VARIABLE( g_variables.m_bomb_esp, bool ) || GET_VARIABLE( g_variables.m_bomb_timer_bar, bool );
		const bool want_nades    = GET_VARIABLE( g_variables.m_thrown_objects, bool );
		if ( !want_weapons && !want_bomb && !want_nades )
			return;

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
				// spent he / flash linger a moment after the blast
				if ( !entry.pBaseEntity->GetSceneNode( ) ||
				     read_schema< int >( entry.pBaseEntity, "C_BaseCSGrenadeProjectile", "m_nExplodeEffectTickBegin" ) > 0 )
					continue;
				const Vector3D pos = entry.pBaseEntity->GetSceneNode( )->GetAbsOrigin( );
				Vector2D screen{ };
				if ( !w2s_live( pos, screen ) )
					continue;

				const char* nade_name = "grenade";
				const char* nade_icon = reinterpret_cast< const char* >( u8"\uE02C" );
				if ( std::strstr( cls, "HEGrenade" ) ) {
					nade_name = "he";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02C" );
				} else if ( std::strstr( cls, "Flashbang" ) ) {
					nade_name = "flash";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02B" );
				} else if ( std::strstr( cls, "Smoke" ) ) {
					nade_name = "smoke";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02D" );
				} else if ( std::strstr( cls, "Molotov" ) || std::strstr( cls, "Incendiary" ) ) {
					nade_name = "molotov";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02E" );
				} else if ( std::strstr( cls, "Decoy" ) ) {
					nade_name = "decoy";
					nade_icon = reinterpret_cast< const char* >( u8"\uE02F" );
				}

				float y = screen.y;
				{
					const bool want_icon = GET_VARIABLE( g_variables.m_thrown_objects_icon, bool );
					// both sub-options off ( the defaults ) used to draw nothing at all
					const bool want_name = GET_VARIABLE( g_variables.m_thrown_objects_name, bool ) || !want_icon;
					if ( want_icon ) {
						const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_icon, nade_icon );
						n_esp::push_text( out, n_esp::esp_font_icon, ImVec2( screen.x - sz.x * 0.5f, y ), nade_icon,
						                  GET_VARIABLE( g_variables.m_thrown_objects_icon_color, c_color ).get_u32( ), 0xFF000000u, 1 );
						y += sz.y + 1.f;
					}
					if ( want_name ) {
						const ImVec2 sz = n_esp::measure_text( n_esp::esp_font_small, nade_name );
						n_esp::push_text( out, n_esp::esp_font_small, ImVec2( screen.x - sz.x * 0.5f, y ), nade_name,
						                  GET_VARIABLE( g_variables.m_thrown_objects_name_color, c_color ).get_u32( ), 0xFF000000u, 2 );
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

std::uint32_t n_esp::hitbox_centers( void* pawn, const char* const* bones, const int n_bones, Vector3D* out )
{
	const hitbox_fns_t& f = hitbox_fns( );
	if ( !pawn || !f.get_set || !f.to_world )
		return 0;
	Transform_t xf[ k_max_hitboxes ];
	CHitbox boxes[ k_max_hitboxes ];
	const int n = seh_read_hitboxes( f, pawn, xf, boxes );

	std::uint32_t found = 0;
	for ( int i = 0; i < n; ++i ) {
		for ( int j = 0; j < n_bones && j < 32; ++j ) {
			if ( ( found & ( 1u << j ) ) || !seh_streq( boxes[ i ].BoneName, bones[ j ] ) )
				continue;
			const Matrix3x4_t frame = xf[ i ].ToMatrix3x4( );
			Vector3D a{ }, b{ };
			Math::VectorTransform( boxes[ i ].Mins, frame, a );
			Math::VectorTransform( boxes[ i ].Maxs, frame, b );
			out[ j ] = ( a + b ) * 0.5f;
			found |= 1u << j;
		}
	}

	static bool logged = false;
	if ( !logged && n > 0 ) {
		logged = true;
		MESSAGE_INFO( "[aimbot] hitbox set %d boxes, wanted %d found mask 0x%X", n, n_bones, found );
		if ( found != ( 1u << n_bones ) - 1u )
			for ( int i = 0; i < n; ++i ) {
				char name[ 64 ] = "?";
				seh_copy_name( boxes[ i ].BoneName, name );
				MESSAGE_INFO( "[aimbot] hitbox %d bone %s group %d", i, name, boxes[ i ].GroupID );
			}
	}
	return found;
}

bool n_esp::hitbox_capsules( void* pawn, std::vector< esp_hitbox_t >& out ) { return read_hitboxes( pawn, out ); }

float n_esp::wall_damage( C_CSPlayerPawn* local, const Vector3D& eye, const Vector3D& point, const int target_index )
{
	bullet_weapon_t weapon{ };
	if ( !local || !local_bullet_weapon( local, weapon ) )
		return 0.f;
	static bullet_trace_t trace{ }; // own buffer: esp flag may run on another thread
	CTraceFilter filter{ local, 0x1C300B, 3, 15 };
	trace               = { };
	trace.array_pointer = trace.elements;
	trace.hit_array     = trace.hit_elements;
	float damage        = 0.f;
	const Vector3D delta = ( point - eye ).Normalize( ) * weapon.range;
	// damage on reaching the target, wall or not ( reaches_through's return = "went through a wall" only )
	if ( !seh_bullet_trace( &trace, eye, delta, &filter, weapon, local->GetTeamNum( ) ) )
		return 0.f;
	bullet_reaches_through( trace, target_index, &damage );
	return damage;
}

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
	n_esp::reset_grenades( );
	g_hit_snapshots.clear( );
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}

void f_esp::on_frame_stage( const int stage )
{
	if ( g_ctx.m_unloading || !g_menu.m_opened || !g_preview_frame_start )
		return;
	g_preview_frame_start = false;
	g_preview_fsn_ms      = GetTickCount64( );
	pose_preview_agents( stage );
}
void f_esp::on_override_view( CViewSetup* ) { }


bool n_esp::preview_agent( preview_agent_t& out )
{
	std::lock_guard lock( g_preview_mutex );
	if ( !g_preview_stamp || GetTickCount64( ) - g_preview_stamp > 1000 )
		return false;
	out = g_preview;
	return true;
}

void n_esp::draw_preview_extras( const esp_player_t& player, const preview_agent_t* live, const w2s_fn& w2s, std::vector< esp_draw_cmd_t >& out )
{
	if ( GET_VARIABLE( g_variables.m_inner_glow, bool ) )
		push_inner_glow( out, player, w2s );
	if ( live && !live->hitboxes.empty( ) && GET_VARIABLE( g_variables.m_players_hitboxes, bool ) )
		push_hitboxes( out, live->cam_origin, live->hitboxes, player.alpha, w2s );
}

namespace
{
	/* hazard: mirrors the head of ImGui_ImplDX11_Data ( ext/imgui/imgui_impl_dx11.cpp ), same as crosshair.cpp, keep in step */
	struct dx11_backend_t {
		ID3D11Device* m_device;
		ID3D11DeviceContext* m_context;
		void *m_vb, *m_ib, *m_vs, *m_layout, *m_vcb;
		ID3D11PixelShader* m_ps;
		ID3D11PixelShader* m_ps_a8;
	};

	dx11_backend_t* backend( )
	{
		return ImGui::GetCurrentContext( ) ? static_cast< dx11_backend_t* >( ImGui::GetIO( ).BackendRendererUserData ) : nullptr;
	}

	/* outline only: dilated agent alpha minus the body itself. the old offset-copy glow filled the body too, and translucent chams
	   ( fresnel ) showed that fill through = whole model glowed */
	constexpr const char* k_outline_ps = R"(
Texture2D t_tex : register(t0);
SamplerState s_tex : register(s0);
cbuffer outline_cb : register(b0) { float4 g_params; };
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
float body(float2 uv)
{
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return 0.0;
    return t_tex.SampleLevel(s_tex, uv, 0).a;
}
float4 main(PS_INPUT i) : SV_Target
{
    float2 texel = float2(abs(ddx(i.uv.x)), abs(ddy(i.uv.y)));
    float glow = 0.0;
    [unroll] for (int r = 1; r <= 4; ++r) {
        float dist = g_params.x * r / 4.0;
        float fall = 1.0 - (r - 1) * 0.22;
        [unroll] for (int d = 0; d < 16; ++d) {
            float a = 6.2831853 * (d + 0.5 * (r & 1)) / 16.0;
            glow = max(glow, body(i.uv + float2(cos(a), sin(a)) * dist * texel) * fall);
        }
    }
    float rim = glow * (1.0 - smoothstep(0.02, 0.2, body(i.uv)));
    return float4(i.col.rgb, i.col.a * rim);
}
)";

	/* internal glow: signed distance to the body ( smooth union of tapered capsules ) or box, alpha = edge falloff inward.
	   h0 = count, mode ( 1 = box in s[ 0 ] ), falloff px, smooth px; h1 = fill, intensity; s = ( a, b ) then ( ra, rb ) per capsule */
	constexpr const char* k_inner_ps = R"(
cbuffer inner_cb : register(b0) { float4 h0; float4 h1; float4 s[48]; };
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
float capsule(float2 p, float4 seg, float2 r)
{
    float2 pa = p - seg.xy, ba = seg.zw - seg.xy;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-4));
    return length(pa - ba * h) - lerp(r.x, r.y, h);
}
float smin(float a, float b, float k)
{
    float h = saturate(0.5 + 0.5 * (b - a) / k);
    return lerp(b, a, h) - k * h * (1.0 - h);
}
float4 main(PS_INPUT i) : SV_Target
{
    float2 p = i.pos.xy;
    float d = 1e5;
    if (h0.y > 0.5) {
        float2 c = (s[0].xy + s[0].zw) * 0.5, e = (s[0].zw - s[0].xy) * 0.5;
        float2 q = abs(p - c) - e;
        d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
    } else {
        int n = (int)h0.x;
        [loop] for (int k = 0; k < 24; ++k) {
            if (k >= n) break;
            d = smin(d, capsule(p, s[2 * k], s[2 * k + 1].xy), max(h0.w, 0.01));
        }
    }
    float inside = saturate(0.5 - d);
    float rim = exp(-max(-d, 0.0) / max(h0.z, 0.01));
    return float4(i.col.rgb, i.col.a * inside * saturate((h1.x + (1.0 - h1.x) * rim) * h1.y));
}
)";

	/* render thread. one compiled pixel shader + cbuffer, swapped into the backend for the draws between on / off callbacks */
	struct custom_ps_t {
		const char* src;
		UINT cb_bytes;
		const char* tag;
		ID3D11PixelShader* ps = nullptr;
		ID3D11Buffer* cb      = nullptr;
		bool failed           = false;
	};
	custom_ps_t g_outline{ k_outline_ps, 16, "preview outline" };
	custom_ps_t g_inner{ k_inner_ps, 50 * 16, "inner glow" };
	ID3D11PixelShader* g_ps_saved[ 2 ]{ };

	bool ps_ready( dx11_backend_t* bd, custom_ps_t& s )
	{
		if ( s.ps && s.cb )
			return true;
		if ( s.failed || !bd || !bd->m_device )
			return false;
		s.failed = true;
		ID3DBlob *blob = nullptr, *errors = nullptr;
		if ( FAILED( D3DCompile( s.src, std::strlen( s.src ), nullptr, nullptr, nullptr, "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors ) ) ) {
			MESSAGE_ERROR( "[esp] %s shader: %s", s.tag, errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "D3DCompile failed" );
			if ( errors )
				errors->Release( );
			return false;
		}
		if ( errors )
			errors->Release( );
		const HRESULT ps = bd->m_device->CreatePixelShader( blob->GetBufferPointer( ), blob->GetBufferSize( ), nullptr, &s.ps );
		blob->Release( );
		D3D11_BUFFER_DESC desc{ };
		desc.ByteWidth      = s.cb_bytes;
		desc.Usage          = D3D11_USAGE_DYNAMIC;
		desc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if ( FAILED( ps ) || FAILED( bd->m_device->CreateBuffer( &desc, nullptr, &s.cb ) ) ) {
			MESSAGE_ERROR( "[esp] %s: shader / buffer create failed", s.tag );
			return false;
		}
		MESSAGE_INFO( "[esp] %s shader ready", s.tag );
		s.failed = false;
		return true;
	}

	/* the backend picks its pixel shader per draw cmd from m_ps / m_ps_a8 */
	void ps_on( custom_ps_t& s, const void* data, const std::size_t bytes )
	{
		dx11_backend_t* const bd = backend( );
		if ( !bd || g_ps_saved[ 0 ] || !ps_ready( bd, s ) )
			return;
		D3D11_MAPPED_SUBRESOURCE mapped{ };
		if ( FAILED( bd->m_context->Map( s.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			return;
		std::memset( mapped.pData, 0, s.cb_bytes );
		std::memcpy( mapped.pData, data, ( std::min )( bytes, static_cast< std::size_t >( s.cb_bytes ) ) );
		bd->m_context->Unmap( s.cb, 0 );
		g_ps_saved[ 0 ] = bd->m_ps;
		g_ps_saved[ 1 ] = bd->m_ps_a8;
		bd->m_ps = bd->m_ps_a8 = s.ps;
		bd->m_context->PSSetConstantBuffers( 0, 1, &s.cb );
	}

	void ps_off( const ImDrawList*, const ImDrawCmd* )
	{
		dx11_backend_t* const bd = backend( );
		if ( !bd || !g_ps_saved[ 0 ] )
			return;
		bd->m_ps        = g_ps_saved[ 0 ];
		bd->m_ps_a8     = g_ps_saved[ 1 ];
		g_ps_saved[ 0 ] = g_ps_saved[ 1 ] = nullptr;
		ID3D11Buffer* const none = nullptr;
		bd->m_context->PSSetConstantBuffers( 0, 1, &none );
	}

	/* user data = radius px * 100 */
	void outline_on( const ImDrawList*, const ImDrawCmd* cmd )
	{
		const float params[ 4 ] = { static_cast< float >( reinterpret_cast< std::intptr_t >( cmd->UserCallbackData ) ) / 100.f, 0.f, 0.f, 0.f };
		ps_on( g_outline, params, sizeof( params ) );
	}

	/* user data = cbuffer copy, alive until the frame after ( callbacks run in this frame's RenderDrawData ) */
	std::deque< std::array< ImVec4, 50 > > g_inner_data;
	int g_inner_frame = -1;

	void inner_on( const ImDrawList*, const ImDrawCmd* cmd )
	{
		ps_on( g_inner, cmd->UserCallbackData, sizeof( std::array< ImVec4, 50 > ) );
	}
}

void n_esp::render_inner_glow( ImDrawList* list, const esp_draw_cmd_t& cmd )
{
	// no shader = the quad would draw as a solid block
	if ( !list || cmd.glow.size( ) < 3 || !ps_ready( backend( ), g_inner ) )
		return;
	if ( g_inner_frame != ImGui::GetFrameCount( ) ) {
		g_inner_frame = ImGui::GetFrameCount( );
		g_inner_data.clear( );
	}
	auto& data = g_inner_data.emplace_back( );
	data.fill( ImVec4( 0.f, 0.f, 0.f, 0.f ) );
	std::copy_n( cmd.glow.begin( ), ( std::min )( cmd.glow.size( ), data.size( ) ), data.begin( ) );
	list->AddCallback( inner_on, data.data( ) );
	list->AddRectFilled( cmd.p1, cmd.p2, cmd.col1 );
	list->AddCallback( ps_off, nullptr );
	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void n_esp::draw_preview_glow( ImDrawList* list, void* texture, const ImVec2 min, const ImVec2 max, const bool visible )
{
	if ( !list || !texture || !GET_VARIABLE( g_variables.m_glow_enable, bool ) )
		return;

	const c_color col  = visible ? GET_VARIABLE( g_variables.m_glow_vis_color, c_color ) : GET_VARIABLE( g_variables.m_glow_invis_color, c_color );
	const float alpha  = col[ 3 ] / 255.f * glow_pulse_alpha( );
	const float radius = std::clamp( GET_VARIABLE( g_variables.m_glow_thickness, float ) * 0.4f, 2.f, 12.f );

	/* quad grown by the radius, uv past 0..1 so the rim outside the image still samples ( shader zeroes out-of-range ) */
	const ImVec2 pad( radius / ( max.x - min.x ), radius / ( max.y - min.y ) );
	const ImU32 tint = IM_COL32( col[ 0 ], col[ 1 ], col[ 2 ], static_cast< int >( std::clamp( alpha, 0.f, 1.f ) * 255.f ) );
	list->AddCallback( outline_on, reinterpret_cast< void* >( static_cast< std::intptr_t >( radius * 100.f ) ) );
	list->AddImage( static_cast< ImTextureID >( texture ), ImVec2( min.x - radius, min.y - radius ), ImVec2( max.x + radius, max.y + radius ),
	                ImVec2( -pad.x, -pad.y ), ImVec2( 1.f + pad.x, 1.f + pad.y ), tint );
	list->AddCallback( ps_off, nullptr );
	list->AddCallback( ImDrawCallback_ResetRenderState, nullptr );
}

void f_esp::on_paint( )
{
	if ( !g_ctx.m_unloading )
		update_preview( );

	// publish, not clear: g_glow_next may hold the menu preview pair ( main menu = not in game )
	if ( g_ctx.m_unloading || !Interfaces::pEngineClient || !Interfaces::pEngineClient->IsInGame( ) ) {
		n_esp::reset_grenades( );
		publish_glow( );
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	C_CSPlayerPawn* local_pawn       = C_CSPlayerPawn::GetLocalPlayer( );
	CCSPlayerController* local_ctrl  = CCSPlayerController::GetLocalPlayer( );
	if ( !local_pawn ) {
		n_esp::reset_grenades( );
		publish_glow( );
		std::lock_guard lock( g_esp_mutex );
		g_esp_cmds.clear( );
		return;
	}

	const auto entities = Cache::GetEntitiesFromCache( );
	std::vector< n_esp::esp_draw_cmd_t > cmds;
	cmds.reserve( 256 );

	collect_players( local_pawn, local_ctrl, entities, cmds );
	collect_edicts( local_pawn, entities, cmds );
	n_esp::collect_grenades( cmds );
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
void f_esp::on_event( void* event, const char* name )
{
	if ( g_ctx.m_unloading || !event || !name || std::strcmp( name, "player_hurt" ) != 0 || !GET_VARIABLE( g_variables.m_players, bool ) ||
	     !GET_VARIABLE( g_variables.m_players_hitboxes, bool ) || GET_VARIABLE( g_variables.m_players_hitboxes_mode, int ) != 1 )
		return;

	C_BaseEntity* const local    = C_CSPlayerPawn::GetLocalPlayer( );
	C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
	C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
	if ( !local || attacker != local || !victim || victim == local )
		return;

	hit_snapshot_t snap;
	snap.time = now_seconds( );
	if ( !read_hitboxes( victim, snap.shapes ) )
		return;
	if ( g_hit_snapshots.size( ) >= 32 )
		g_hit_snapshots.erase( g_hit_snapshots.begin( ) );
	g_hit_snapshots.push_back( std::move( snap ) );
}
void f_esp::on_level_init( const char* )
{
	n_esp::reset_grenades( );
	g_hit_snapshots.clear( );
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
void f_esp::on_level_shutdown( )
{
	n_esp::reset_grenades( );
	g_hit_snapshots.clear( );
	clear_glow( );
	std::lock_guard lock( g_esp_mutex );
	g_esp_cmds.clear( );
	g_player_anim.clear( );
}
