#include "world_internal.h"
#include "../view/vp_removals.h"
#include "csgo_viewmodel.h"
#include "../screen/fx.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace
{
	struct camera_cfg_t {
		std::atomic< bool > m_fov_on{ false }, m_offset_on{ false };
		std::atomic< float > m_fov{ 68.f }, m_x{ 0.f }, m_y{ 0.f }, m_z{ 0.f }, m_roll{ 0.f };
		std::atomic< bool > m_bob_on{ false }, m_sway_on{ false };
		std::atomic< float > m_bob_rate{ 1.f }, m_bob_vertical{ 1.f }, m_bob_lateral{ 1.f }, m_bob_lower{ 1.f }, m_sway{ 1.f };
		std::atomic< bool > m_steady{ false };
		std::atomic< bool > m_csgo_sway{ false };
		std::atomic< float > m_pitch{ 0.f }, m_yaw{ 0.f };
	};
	camera_cfg_t g_cfg{ };

	using fn_arms_motion_t = void( __fastcall* )( void*, float*, float* );
	fn_arms_motion_t o_arms_motion = nullptr;

	/* the turn lag ( csgo CalcViewModelLag shape ) the game adds at 0x1810ca3a3..0x1810ca470: smoothed lag angles at arms
	   +0x1388 / +0x138c / +0x1390 ( stored before use in the same call ), position += fwd( angles - lag * 0.075 ) - fwd( angles ).
	   ponytail: angles here = input angles, the game's are mid-function ( input + bob tilt, a few degrees ): near-identical offset */
	Vector3D game_sway( void* arms, const Vector3D& angles )
	{
		constexpr float k_lag = 0.075f;
		const auto* lag       = reinterpret_cast< const float* >( static_cast< std::uint8_t* >( arms ) + 0x1388 );
		if ( !std::isfinite( lag[ 0 ] ) || !std::isfinite( lag[ 1 ] ) || !std::isfinite( lag[ 2 ] ) )
			return { };
		Vector3D lagged{ }, current{ };
		n_world::angle_vectors( Vector3D( angles.x - lag[ 0 ] * k_lag, angles.y - lag[ 1 ] * k_lag, angles.z - lag[ 2 ] * k_lag ), &lagged, nullptr, nullptr );
		n_world::angle_vectors( angles, &current, nullptr, nullptr );
		return lagged - current;
	}

	template< class T >
	T read_at( const void* base, const std::uint32_t offset )
	{
		T value{ };
		if ( base && offset )
			std::memcpy( &value, static_cast< const std::uint8_t* >( base ) + offset, sizeof( T ) );
		return value;
	}

	/* blend back to the sight line the game does last ( client 0x1808300b0 + 0x18082eff0 ): 0 = none */
	float ironsight_amount( const void* weapon )
	{
		static const std::uint32_t controller = SchemaManager::FindOffsetIn( "C_CSWeaponBase", "m_IronSightController" );
		static const std::uint32_t available  = SchemaManager::FindOffsetIn( "C_IronSightController", "m_bIronSightAvailable" );
		static const std::uint32_t amount     = SchemaManager::FindOffsetIn( "C_IronSightController", "m_flIronSightAmount_Interpolated" );
		static const std::uint32_t mode       = SchemaManager::FindOffsetIn( "C_CSWeaponBase", "m_iIronSightMode" );
		static const std::uint32_t reload     = SchemaManager::FindOffsetIn( "C_CSWeaponBase", "m_bInReload" );
		if ( !controller || !available || !amount || !mode || !read_at< bool >( weapon, controller + available ) || read_at< bool >( weapon, reload ) )
			return 0.f;
		const int state = read_at< int >( weapon, mode );
		return state == 0 || state == 1 ? std::clamp( read_at< float >( weapon, controller + amount ), 0.f, 1.f ) : 0.f;
	}

	/* the game's turn lag out, csgo's in. bob stays the game's */
	void csgo_sway( void* arms, float* position, const Vector3D& ang_in )
	{
		static const std::uint32_t owner_offset = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_hOwnerEntity" );

		const CGlobalVars* globals = Interfaces::GlobalVars( );
		/* arms +0x1394 = curtime of the last full run: the game bailed out early when it is not now */
		if ( !globals || !owner_offset || read_at< float >( arms, 0x1394 ) != globals->CurTime )
			return;
		auto* pawn = static_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( read_at< C_BaseHandle >( arms, owner_offset ) ) );
		if ( !pawn )
			return;
		CPlayer_WeaponServices* services = pawn->GetWeaponServices( );
		const C_BaseEntity* weapon       = services ? EntitySystem::GetEntityByHandle( services->GetWeaponHandle( ) ) : nullptr;

		/* one per arms entity and player, like csgo's viewmodel */
		struct arms_state_t {
			const void* m_pawn = nullptr;
			n_csgo_viewmodel::sway_t m_sway;
		};
		static std::unordered_map< const void*, arms_state_t > s_states;
		if ( s_states.size( ) > 16 )
			s_states.clear( );
		arms_state_t& state = s_states[ arms ];
		if ( state.m_pawn != pawn )
			state = { pawn };

		/* arms +0x1398 = jump lower, 0.2 deg each */
		using n_csgo_viewmodel::vec_t;
		const vec_t bobbed = n_csgo_viewmodel::cs2_bobbed( { ang_in.x - read_at< float >( arms, 0x1398 ) * 0.2f, ang_in.y, ang_in.z }, read_at< vec_t >( arms, 0x1364 ) );
		const vec_t ours   = state.m_sway.frame( globals->CurTime, bobbed, g_cfg.m_sway_on ? 1.6f * g_cfg.m_sway : 1.6f );
		const vec_t move   = ( ours - n_csgo_viewmodel::cs2_sway( bobbed, read_at< vec_t >( arms, 0x1388 ) ) ) * ( 1.f - ironsight_amount( weapon ) );
		if ( !std::isfinite( move.x + move.y + move.z ) )
			return;

		position[ 0 ] += move.x;
		position[ 1 ] += move.y;
		position[ 2 ] += move.z;
	}

	/* ---- true motion blur viewmodel bones ---- */

	/* bone arrays belong to the animation system: a model swap can free one under us */
	bool seh_copy( void* out, const void* from, const std::size_t size )
	{
		__try {
			std::memcpy( out, from, size );
			return true;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	template< class T >
	bool seh_field( const void* base, const std::uint32_t offset, T& out )
	{
		return base && offset && seh_copy( &out, static_cast< const std::uint8_t* >( base ) + offset, sizeof( T ) );
	}

	/* CSkeletonInstance::LookupBone ( client 0x180ab4e70 ): ( skeleton, name ) -> index into the bone array, -1 = none */
	using fn_lookup_bone_t = int( __fastcall* )( const void*, const char* );

	int seh_lookup_bone( const fn_lookup_bone_t lookup, const void* node, const char* name )
	{
		__try {
			return lookup( node, name );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return -1;
		}
	}

	/* bones of the arms node by name. CModelState +0x80 = CBoneData* ( 32 byte stride: position, scale, quat ), +0x88 = ready bits, +0x94 = u16 count
	   ( client 0x180943533..0x1809435a8 ). bits are wiped on invalidate while the positions stay: none set = go by position alone */
	bool read_bones( const void* node, n_motion_blur_math::gun_sample_t& sample )
	{
		using n_motion_blur_math::k_gun_bones;
		static const std::uint32_t state  = SchemaManager::FindOffsetIn( "CSkeletonInstance", "m_modelState" );
		static const std::uint32_t handle = SchemaManager::FindOffsetIn( "CModelState", "m_hModel" );
		static const auto lookup          = reinterpret_cast< fn_lookup_bone_t >(
            Utils::Memory::SignatureScan( "client.dll", "40 53 48 83 EC 20 48 8B C2 48 8B D9 48 85 D2 74 14 80 3A 00 74 0F BA 26" ) );
		static const void* s_model = nullptr;
		static int s_index[ k_gun_bones ]{ }, s_total = 0, s_wait = 0;
		const std::uint8_t* bones = nullptr;
		const std::uint32_t* bits = nullptr;
		const void* model         = nullptr;
		std::uint16_t total       = 0;
		if ( !lookup || !state || !handle || !seh_field( node, state + 0x80, bones ) || !seh_field( node, state + 0x88, bits ) ||
		     !seh_field( node, state + 0x94, total ) || !seh_field( node, state + handle, model ) || !bones || !total || total > 1024 || !model )
			return false;
		/* no root = model not ready yet: asked again every 64 frames */
		if ( model != s_model || total != s_total || ( s_index[ 0 ] < 0 && ++s_wait >= 64 ) ) {
			s_model = model;
			s_total = total;
			s_wait  = 0;
			char list[ 160 ]{ };
			for ( int i = 0; i < k_gun_bones; ++i ) {
				s_index[ i ]      = seh_lookup_bone( lookup, node, n_motion_blur_math::k_gun_bone_names[ i ] );
				const size_t used = std::strlen( list );
				std::snprintf( list + used, sizeof( list ) - used, " %d", s_index[ i ] );
			}
			MESSAGE_INFO( "[f_screen] mb gun: arms model %p, %d bones, root wpn hands fingers thumbs forearms =%s", model, total, list );
		}

		std::uint32_t set[ 32 ]{ };
		if ( !bits || !seh_copy( set, bits, static_cast< std::size_t >( total + 31 ) / 32 * 4 ) )
			std::memset( set, 0, sizeof( set ) );
		const bool any = std::any_of( std::begin( set ), std::end( set ), []( const std::uint32_t word ) { return word != 0; } );
		for ( int i = 0; i < k_gun_bones; ++i ) {
			n_motion_blur_math::gun_bone_t& bone = sample.m_bones[ i ];
			bone                                 = { };
			const int index                      = s_index[ i ];
			float raw[ 8 ];
			if ( index < 0 || index >= total || ( any && !( set[ index / 32 ] >> ( index % 32 ) & 1u ) ) || !seh_copy( raw, bones + index * 0x20, sizeof( raw ) ) )
				continue;
			/* never computed = junk memory, far off or not a number */
			bone.m_ready = true;
			for ( int c = 0; c < 3; ++c )
				bone.m_ready = bone.m_ready && std::fabs( raw[ c ] - sample.m_node_origin[ c ] ) < 100.f;
			if ( !bone.m_ready )
				continue;
			std::memcpy( bone.m_pos, raw, sizeof( bone.m_pos ) );
			std::memcpy( bone.m_quat, raw + 4, sizeof( bone.m_quat ) );
		}
		sample.m_model = model;
		sample.m_gun   = 0xFFFFFFFFu;
		return sample.m_bones[ 0 ].m_ready;
	}

	/* bones sit on the pose the hook placed last time ( + post-hook game offsets ); the pose placed now + the camera it came from go along.
	   a call on the same bone build ( hook ran twice, gun hidden ) would see the newer pose under old bones: skipped, only its placement kept.
	   same bones on an unmoved node = standing still, goes through */
	void sample_gun( void* arms, const Vector3D& pos_in, const Vector3D& ang_in, const float* pos_out, const float* ang_out )
	{
		static const void* last_arms = nullptr;
		static float placed[ 6 ]{ }, last_node[ 6 ]{ };
		static n_motion_blur_math::gun_bone_t last_bones[ n_motion_blur_math::k_gun_bones ]{ };
		static const std::uint32_t scene_node   = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_pGameSceneNode" );
		static const std::uint32_t abs_origin   = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_vecAbsOrigin" );
		static const std::uint32_t abs_rotation = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_angAbsRotation" );
		n_motion_blur_math::gun_sample_t sample{ };
		const void* node = nullptr;
		if ( !abs_origin || !abs_rotation || !seh_field( arms, scene_node, node ) || !node || !seh_field( node, abs_origin, sample.m_node_origin ) ||
		     !seh_field( node, abs_rotation, sample.m_node_angles ) )
			return;
		const float camera[ 6 ] = { pos_in.x, pos_in.y, pos_in.z, ang_in.x, ang_in.y, ang_in.z };
		std::memcpy( sample.m_camera_origin, camera, sizeof( float ) * 3 );
		std::memcpy( sample.m_camera_angles, camera + 3, sizeof( float ) * 3 );
		std::memcpy( sample.m_arms_origin, pos_out, sizeof( float ) * 3 );
		std::memcpy( sample.m_arms_angles, ang_out, sizeof( float ) * 3 );
		float node_pose[ 6 ];
		std::memcpy( node_pose, sample.m_node_origin, sizeof( float ) * 3 );
		std::memcpy( node_pose + 3, sample.m_node_angles, sizeof( float ) * 3 );

		const bool ok = read_bones( node, sample );
		/* pawn = arms owner, like csgo_sway */
		static const std::uint32_t owner = SchemaManager::FindOffsetIn( "C_BaseEntity", "m_hOwnerEntity" );
		if ( auto* const pawn = owner ? static_cast< C_CSPlayerPawn* >( EntitySystem::GetEntityByHandle( read_at< C_BaseHandle >( arms, owner ) ) ) : nullptr )
			if ( CPlayer_WeaponServices* const services = pawn->GetWeaponServices( ) )
				std::memcpy( &sample.m_gun, &services->GetWeaponHandle( ), sizeof( sample.m_gun ) );
		const auto same_bone  = []( const n_motion_blur_math::gun_bone_t& a, const n_motion_blur_math::gun_bone_t& b ) {
            return a.m_ready == b.m_ready && !std::memcmp( a.m_pos, b.m_pos, sizeof( a.m_pos ) ) && !std::memcmp( a.m_quat, b.m_quat, sizeof( a.m_quat ) );
		};
		const bool same_build = ok && arms == last_arms && std::equal( std::begin( last_bones ), std::end( last_bones ), std::begin( sample.m_bones ), same_bone ) &&
		                        std::memcmp( last_node, node_pose, sizeof( node_pose ) );
		sample.m_have_built = arms == last_arms;
		std::memcpy( sample.m_built_origin, placed, sizeof( float ) * 3 );
		std::memcpy( sample.m_built_angles, placed + 3, sizeof( float ) * 3 );
		last_arms = arms;
		std::copy( std::begin( sample.m_bones ), std::end( sample.m_bones ), last_bones );
		std::memcpy( placed, pos_out, sizeof( float ) * 3 );
		std::memcpy( placed + 3, ang_out, sizeof( float ) * 3 );
		if ( same_build ) {
			n_motion_blur::on_arms_repeat( );
			return;
		}
		std::memcpy( last_node, node_pose, sizeof( node_pose ) );
		n_motion_blur::on_arms( sample );
	}

	/* C_CS2HudModelArms viewmodel motion ( client 0x1810caf20, only caller C_CS2HudModelArms::UpdateAndSetupView 0x1810d64b0 ):
	   ( arms, in/out position, in/out angles ). all of cs2's procedural bob, landing dip and turn lag is added here from state
	   kept on the arms ( +0x1350..+0x13a0 ). the game's own result is rescaled: position change per camera axis minus the
	   turn lag = bob, turn lag = sway; the defaults of botox's convars give 1 = stock */
	void __fastcall hk_arms_motion( void* arms, float* position, float* angles )
	{
		if ( g_ctx.m_unloading || !position || !angles ) {
			o_arms_motion( arms, position, angles );
			return;
		}

		const Vector3D pos_in( position[ 0 ], position[ 1 ], position[ 2 ] ), ang_in( angles[ 0 ], angles[ 1 ], angles[ 2 ] );

		/* arms +0x1350 = bob phase: += smoothed speed ( +0x1360 ) * k each call, then fed to sin / cos ( 0x1810c9fc4..0x1810ca010 ) */
		auto* phase       = reinterpret_cast< float* >( static_cast< std::uint8_t* >( arms ) + 0x1350 );
		const float phase_in = *phase;

		o_arms_motion( arms, position, angles );

		/* Mori disable viewmodel bob and sway: speed bob, turn lag and airborne offset are all added in here, output = input */
		const bool steady = g_cfg.m_steady;
		if ( steady ) {
			static bool logged = false;
			if ( !logged ) {
				logged = true;
				MESSAGE_INFO( "[vp_removals] viewmodel steady: motion pos %.2f %.2f %.2f ang %.2f %.2f dropped", position[ 0 ] - pos_in.x,
				              position[ 1 ] - pos_in.y, position[ 2 ] - pos_in.z, angles[ 0 ] - ang_in.x, angles[ 1 ] - ang_in.y );
			}
			position[ 0 ] = pos_in.x;
			position[ 1 ] = pos_in.y;
			position[ 2 ] = pos_in.z;
			angles[ 0 ]   = ang_in.x;
			angles[ 1 ]   = ang_in.y;
			angles[ 2 ]   = ang_in.z;
		}

		if ( !steady && g_cfg.m_bob_on && std::isfinite( phase_in ) && std::isfinite( *phase ) )
			*phase = phase_in + ( *phase - phase_in ) * g_cfg.m_bob_rate;

		const Vector3D sway = !steady && ( g_cfg.m_sway_on || g_cfg.m_bob_on ) ? game_sway( arms, ang_in ) : Vector3D{ };

		if ( !steady && g_cfg.m_bob_on ) {
			Vector3D forward{ }, right{ }, up{ };
			n_world::angle_vectors( ang_in, &forward, &right, &up );
			const Vector3D d( position[ 0 ] - pos_in.x - sway.x, position[ 1 ] - pos_in.y - sway.y, position[ 2 ] - pos_in.z - sway.z );
			const auto along = [ & ]( const Vector3D& axis ) { return d.x * axis.x + d.y * axis.y + d.z * axis.z; };
			const Vector3D out = pos_in + sway + forward * ( along( forward ) * g_cfg.m_bob_lower ) + right * ( along( right ) * g_cfg.m_bob_lateral ) +
			                     up * ( along( up ) * g_cfg.m_bob_vertical );
			position[ 0 ] = out.x;
			position[ 1 ] = out.y;
			position[ 2 ] = out.z;
		}

		if ( !steady && g_cfg.m_csgo_sway )
			csgo_sway( arms, position, ang_in );
		else if ( !steady && g_cfg.m_sway_on ) {
			const float extra = g_cfg.m_sway - 1.f;
			position[ 0 ] += sway.x * extra;
			position[ 1 ] += sway.y * extra;
			position[ 2 ] += sway.z * extra;
		}

		/* velocity viewmodel_adjust rotation x / y, z = roll */
		const float roll = g_cfg.m_roll, pitch = g_cfg.m_pitch, yaw = g_cfg.m_yaw;
		if ( ( roll != 0.f || pitch != 0.f || yaw != 0.f ) && g_cfg.m_offset_on ) {
			C_CSPlayerPawn* pawn = n_world::local_pawn( );
			if ( pawn && pawn->IsEntityAlive( ) && !n_world::scoped( pawn ) ) {
				angles[ 0 ] += pitch;
				angles[ 1 ] = std::remainder( angles[ 1 ] + yaw, 360.f );
				angles[ 2 ] += roll;
			}
		}

		if ( n_motion_blur::wants_bones( ) )
			sample_gun( arms, pos_in, ang_in, position, angles );
	}

	bool g_third_person_on = false;

	using fn_viewmodel_offsets_t = void( __fastcall* )( void*, float*, float* );
	fn_viewmodel_offsets_t o_viewmodel_offsets = nullptr;

	/* GetViewModelOffsets ( client 0x1808ceff0 ): ( pawn, out xyz, out fov ), clamped by 0x1808c6620 before it returns.
	   fov feeds ClientModeCSNormal vtable[28] GetViewModelFOV, offsets feed the viewmodel placement */
	void __fastcall hk_viewmodel_offsets( void* pawn, float* offsets, float* fov )
	{
		o_viewmodel_offsets( pawn, offsets, fov );
		if ( g_ctx.m_unloading )
			return;

		if ( fov && g_cfg.m_fov_on )
			*fov = std::clamp( g_cfg.m_fov.load( ), 1.f, 179.f );
		if ( fov )
			n_motion_blur::on_viewmodel_fov( *fov );

		if ( !offsets || !pawn || !g_cfg.m_offset_on )
			return;

		const float x = g_cfg.m_x, y = g_cfg.m_y, z = g_cfg.m_z;
		if ( x == 0.f && y == 0.f && z == 0.f )
			return;

		auto* player = static_cast< C_CSPlayerPawn* >( pawn );
		if ( player->GetHealth( ) <= 0 || n_world::scoped( player ) )
			return;

		offsets[ 0 ] = x;
		offsets[ 1 ] = y;
		offsets[ 2 ] = z;
	}

	/* botox c_trace hull ( velocity thirdperson hull size slider ): line trace here ( CRay hull layout unverified ), pulled back by the hull size instead */
	float collide( const Vector3D& from, const Vector3D& to, C_CSPlayerPawn* pawn )
	{
		const float k_hull = std::clamp( GET_VARIABLE( g_variables.m_third_person_hull, float ), 0.f, 20.f );
		CGameTrace trace{ };
		if ( !n_world::trace_line( from, to, pawn, trace ) || trace.Fraction >= 1.f )
			return 1.f;
		const float length = ( to - from ).Length( );
		if ( length <= 0.f )
			return 0.f;
		return ( std::max )( 0.f, trace.Fraction - k_hull / length );
	}
}

void n_world::camera_setup( )
{
	HooksManager::CreateHook( "GetViewModelOffsets", "client.dll",
	                          "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 49 8B E8 48 8B F2 48 8B F9 E8", false,
	                          &o_viewmodel_offsets, reinterpret_cast< void* >( hk_viewmodel_offsets ) );
	HooksManager::CreateHook( "HudModelArmsMotion", "client.dll", "48 8B C4 55 56 57 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 48 8B F9 49 8B F0 8B 89",
	                          false, &o_arms_motion, reinterpret_cast< void* >( hk_arms_motion ) );
}

void n_world::camera_snapshot( )
{
	g_cfg.m_fov_on    = GET_VARIABLE( g_variables.m_viewmodel_fov_enable, bool );
	g_cfg.m_fov       = GET_VARIABLE( g_variables.m_viewmodel_fov, float );
	g_cfg.m_offset_on = GET_VARIABLE( g_variables.m_viewmodel_offset_enable, bool );
	g_cfg.m_x         = GET_VARIABLE( g_variables.m_viewmodel_x, float );
	g_cfg.m_y         = GET_VARIABLE( g_variables.m_viewmodel_y, float );
	g_cfg.m_z         = GET_VARIABLE( g_variables.m_viewmodel_z, float );
	g_cfg.m_roll      = GET_VARIABLE( g_variables.m_viewmodel_roll, float );
	g_cfg.m_pitch     = GET_VARIABLE( g_variables.m_viewmodel_pitch, float );
	g_cfg.m_yaw       = GET_VARIABLE( g_variables.m_viewmodel_yaw, float );
	g_cfg.m_steady    = GET_VARIABLE( g_variables.m_viewmodel_steady, bool );

	g_cfg.m_csgo_sway = GET_VARIABLE( g_variables.m_viewmodel_csgo, bool );

	/* botox cl_bobamt_vert 0.25, cl_bobamt_lat 0.4, cl_bob_lower_amt 21, cl_wpn_sway_scale 1.6 = stock */
	g_cfg.m_bob_on       = GET_VARIABLE( g_variables.m_viewmodel_bob, bool );
	g_cfg.m_bob_rate     = 0.98f / ( std::max )( GET_VARIABLE( g_variables.m_viewmodel_bob_cycle, float ), 0.01f );
	g_cfg.m_bob_vertical = GET_VARIABLE( g_variables.m_viewmodel_bob_vertical, float ) / 0.25f;
	g_cfg.m_bob_lateral  = GET_VARIABLE( g_variables.m_viewmodel_bob_lateral, float ) / 0.4f;
	g_cfg.m_bob_lower    = GET_VARIABLE( g_variables.m_viewmodel_bob_lower, float ) / 21.f;
	g_cfg.m_sway_on      = GET_VARIABLE( g_variables.m_weapon_sway, bool );
	g_cfg.m_sway         = GET_VARIABLE( g_variables.m_weapon_sway_scale, float ) / 1.6f;
}

void n_world::camera_restore( )
{
	if ( !g_third_person_on || !Interfaces::pCSGOInput )
		return;
	Interfaces::pCSGOInput->SetThirdPerson( false );
	g_third_person_on = false;
}

void n_world::camera_override_view( CViewSetup* setup )
{
	C_CSPlayerPawn* pawn = local_pawn( );
	const bool alive     = pawn && pawn->IsEntityAlive( );

	if ( GET_VARIABLE( g_variables.m_world_fov_enable, bool ) && alive && !scoped( pawn ) )
		setup->Fov += GET_VARIABLE( g_variables.m_world_fov, float );
	n_vp_removals::override_fov( setup, pawn );

	CCSGOInput* input = Interfaces::pCSGOInput;
	if ( !input )
		return;

	const bool wanted = GET_VARIABLE( g_variables.m_third_person, bool ) && bind_active( GET_VARIABLE( g_variables.m_third_person_key, key_bind_t ) ) &&
	                    alive && !C_CSPlayerPawn::DemoWatchMode( );
	if ( !wanted ) {
		camera_restore( );
		return;
	}

	const Vector3D* view = input->GetViewAngles( );
	if ( !view )
		return;

	const bool collision = GET_VARIABLE( g_variables.m_third_person_collision, bool );
	const Vector3D eye   = pawn->GetEyePosition( );

	Vector3D forward{ };
	angle_vectors( Vector3D( view->x, view->y, 0.f ), &forward, nullptr, nullptr );

	float distance = GET_VARIABLE( g_variables.m_third_person_distance, float );
	if ( collision )
		distance *= collide( eye, eye - forward * distance, pawn );

	input->SetThirdPerson( true );
	g_third_person_on = true;

	const Vector3D from = eye - forward * distance;
	setup->Origin       = from;
	/* game cam yaw lags input: look dir must match offset dir or player sways on turn */
	setup->Angles = Vector3D( view->x, view->y, 0.f );

	/* c_thirdpersonshoulder: shift in camera right / up */
	const float side = GET_VARIABLE( g_variables.m_third_person_offset_side, float );
	const float up   = GET_VARIABLE( g_variables.m_third_person_offset_up, float );
	if ( side == 0.f && up == 0.f )
		return;

	Vector3D right{ }, up_dir{ };
	angle_vectors( setup->Angles, nullptr, &right, &up_dir );

	const Vector3D to = from + right * side + up_dir * up;
	setup->Origin     = collision ? from + ( to - from ) * collide( from, to, pawn ) : to;
}
