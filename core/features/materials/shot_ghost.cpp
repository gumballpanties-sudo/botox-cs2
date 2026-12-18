#include "shot_ghost.h"
#include "shot_pick.h"
#include "materials.h"
#include "../hud/hud.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace
{
	/* client 0x180abf151, the call that makes a player's scene object: mesh system + vtable slot, world group lookups, render game system */
	using fn_create_t      = void*( __fastcall* )( void*, void*, const float*, const char*, std::uint64_t, std::uint64_t, void* );
	using fn_world_id_t    = int*( __fastcall* )( void*, int* );
	using fn_world_group_t = void*( __fastcall* )( void*, int );
	using fn_delete_t      = void( __fastcall* )( void*, void* );

	struct fns_t {
		bool m_ok                      = false;
		void** m_mesh_system           = nullptr;
		std::uint32_t m_create_slot    = 0;
		fn_world_id_t m_world_id       = nullptr;
		void** m_render_system         = nullptr;
		fn_world_group_t m_world_group = nullptr;
		void* m_scene_system           = nullptr;
		fn_delete_t m_delete           = nullptr;
		std::uint32_t m_state = 0, m_model = 0, m_transform = 0;
	};
	fns_t g_fns{ };

	struct pose_t {
		int m_index = 0;
		alignas( 16 ) float m_root[ 8 ]{ }; // x y z, scale, quat
		std::vector< float > m_bones{ };    // 8 floats a bone
	};

	constexpr int k_shots = 16;
	std::vector< pose_t > g_shots[ k_shots ]{ };
	float g_sent[ k_shots ]{ };
	unsigned int g_next_shot = 0;
	int g_last_fired         = -1;
	bool g_want              = false;
	std::vector< pose_t > g_pending{ };

	struct slot_t {
		std::atomic< void* > m_object{ nullptr };
		std::atomic< float > m_alpha{ 0.f };
		int m_victim = 0;
		float m_time = 0.f;
		int m_dying  = 0; // passes of objects( ) since it got hidden
	};
	constexpr int k_slots = 24;
	slot_t g_slots[ k_slots ]{ };
	std::atomic< int > g_used{ 0 };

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
	bool read( const void* base, const std::uint32_t offset, T& out )
	{
		return base && seh_copy( &out, static_cast< const std::uint8_t* >( base ) + offset, sizeof( T ) );
	}

	/* CModelState +0x80 = CBoneData*, +0x94 = u16 count ( camera.cpp read_bones ) */
	bool read_pose( const int index, pose_t& out )
	{
		C_BaseEntity* const pawn = EntitySystem::GetEntityByIndex( index );
		const void* const node   = pawn ? pawn->GetSceneNode( ) : nullptr;
		const void* bones        = nullptr;
		std::uint16_t count      = 0;
		if ( !node || !seh_copy( out.m_root, reinterpret_cast< const std::uint8_t* >( node ) + g_fns.m_transform, sizeof( out.m_root ) ) ||
		     !read( node, g_fns.m_state + 0x80, bones ) || !read( node, g_fns.m_state + 0x94, count ) || !bones || !count || count > 1024 )
			return false;
		out.m_index = index;
		out.m_bones.resize( static_cast< std::size_t >( count ) * 8 );
		return seh_copy( out.m_bones.data( ), bones, out.m_bones.size( ) * sizeof( float ) );
	}

	/* type flags: game passes 0x4100000001 = opaque | reflects | cast shadows ( names: scenesystem 0x1800c7c30 ), ghost = no shadow */
	void* seh_create( const fns_t* f, void* node, void* model, const float* root )
	{
		__try {
			int id            = 0;
			id                = *f->m_world_id( node, &id );
			void* const group = f->m_world_group( *f->m_render_system, id );
			void* const mesh  = *f->m_mesh_system;
			if ( !group || !mesh )
				return nullptr;
			void* const object = reinterpret_cast< fn_create_t >( ( *static_cast< void*** >( mesh ) )[ f->m_create_slot ] )(
				mesh, model, root, "AnimatableSceneObjectDesc", id ? 0x2000000000ull : 0x2000000008ull, 0x100000001ull, group );
			if ( object )
				*reinterpret_cast< std::uint32_t* >( static_cast< std::uint8_t* >( object ) + 0xc0 ) = 0xffffffffu;
			return object;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return nullptr;
		}
	}

	/* CSceneAnimatableObject +0xd0 = bone count, +0xd8 = world matrices. +0x110 ( skeleton that refills them each frame ) stays null,
	   that is what keeps the pose frozen. returns bones written */
	int seh_write_bones( void* object, const float* bones, const int count, const float* root )
	{
		__try {
			const int have   = *reinterpret_cast< const int* >( static_cast< std::uint8_t* >( object ) + 0xd0 );
			float* const out = *reinterpret_cast< float** >( static_cast< std::uint8_t* >( object ) + 0xd8 );
			int written      = 0;
			for ( int i = 0; out && i < have && i < count; ++i )
				written += n_shot_pick::bone_matrix( bones + i * 8, root, out + i * 12 );
			return written;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return 0;
		}
	}

	/* CSceneSystem::DeleteSceneObject: unhooks now, frees once no view uses it */
	void seh_delete( const fns_t* f, void* object )
	{
		__try {
			f->m_delete( f->m_scene_system, object );
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
		}
	}

	void hide( slot_t& slot )
	{
		slot.m_alpha.store( 0.f, std::memory_order_relaxed );
		if ( !slot.m_dying )
			slot.m_dying = 1;
	}

	void spawn( const pose_t& pose )
	{
		slot_t* free   = nullptr;
		slot_t* oldest = nullptr;
		for ( slot_t& slot : g_slots ) {
			if ( !slot.m_object.load( std::memory_order_relaxed ) ) {
				free = free ? free : &slot;
				continue;
			}
			if ( slot.m_victim == pose.m_index )
				hide( slot );
			if ( !slot.m_dying && ( !oldest || slot.m_time < oldest->m_time ) )
				oldest = &slot;
		}
		if ( !free ) {
			if ( oldest )
				hide( *oldest );
			return;
		}

		C_BaseEntity* const pawn = EntitySystem::GetEntityByIndex( pose.m_index );
		void* const node         = pawn && pawn->IsEntityPlayer( ) ? pawn->GetSceneNode( ) : nullptr;
		void* model              = nullptr;
		if ( !node || !read( node, g_fns.m_state + g_fns.m_model, model ) || !model )
			return;

		void* const object = seh_create( &g_fns, node, model, pose.m_root );
		const int count    = static_cast< int >( pose.m_bones.size( ) / 8 );
		const int written  = object ? seh_write_bones( object, pose.m_bones.data( ), count, pose.m_root ) : 0;

		static int s_logged = 0;
		if ( s_logged++ < 10 )
			MESSAGE_INFO( "[shot ghost] victim %d object %p bones %d / %d", pose.m_index, object, written, count );
		if ( !object )
			return;

		free->m_victim = pose.m_index;
		free->m_time   = n_materials::now( );
		/* no pose = never shown, still deleted */
		free->m_dying = written ? 0 : 1;
		free->m_alpha.store( written ? 1.f : 0.f, std::memory_order_relaxed );
		free->m_object.store( object, std::memory_order_release );
		g_used.fetch_add( 1, std::memory_order_relaxed );
	}
}

void n_shot_ghost::setup( )
{
	fns_t& f = g_fns;
	if ( std::uint8_t* const hit = Utils::Memory::SignatureScan( "client.dll",
	                                                             "48 8B 05 ? ? ? ? 48 8D 54 24 ? 48 8B 08 48 8B B9 ? ? ? ? 48 8B CE E8 ? ? ? ? 48 8B 0D ? ? ? ? 8B 10 E8 ? ? ? ?" ) ) {
		f.m_mesh_system   = reinterpret_cast< void** >( Utils::Memory::RelativeAddress( hit, 3, 7 ) );
		f.m_create_slot   = *reinterpret_cast< const std::uint32_t* >( hit + 18 ) / 8;
		f.m_world_id      = reinterpret_cast< fn_world_id_t >( Utils::Memory::RelativeAddress( hit + 25, 1, 5 ) );
		f.m_render_system = reinterpret_cast< void** >( Utils::Memory::RelativeAddress( hit + 30, 3, 7 ) );
		f.m_world_group   = reinterpret_cast< fn_world_group_t >( Utils::Memory::RelativeAddress( hit + 39, 1, 5 ) );
	}

	using fn_interface_t = void*( * )( const char*, int* );
	const HMODULE scene  = GetModuleHandleA( "scenesystem.dll" );
	const auto get       = scene ? reinterpret_cast< fn_interface_t >( GetProcAddress( scene, "CreateInterface" ) ) : nullptr;
	f.m_scene_system     = get ? get( "SceneSystem_002", nullptr ) : nullptr;
	std::uint8_t* const remove = Utils::Memory::SignatureScan( "scenesystem.dll", "48 85 D2 0F 84 ? ? ? ? 48 8B C4 48 89 50 10 53 41 56 48 83 EC 58" );
	/* slot 16 on the interface we hold = right this pointer too */
	if ( remove && f.m_scene_system && ( *static_cast< void*** >( f.m_scene_system ) )[ 16 ] == remove )
		f.m_delete = reinterpret_cast< fn_delete_t >( remove );

	f.m_state     = SchemaManager::FindOffsetIn( "CSkeletonInstance", "m_modelState" );
	f.m_model     = SchemaManager::FindOffsetIn( "CModelState", "m_hModel" );
	f.m_transform = SchemaManager::FindOffsetIn( "CGameSceneNode", "m_nodeToWorld" );
	f.m_ok        = f.m_mesh_system && f.m_create_slot && f.m_create_slot < 64 && f.m_delete && f.m_state && f.m_model && f.m_transform;
	MESSAGE_INFO( "[shot ghost] mesh %p slot %u render %p delete %p state 0x%x model 0x%x transform 0x%x -> %s", static_cast< void* >( f.m_mesh_system ),
	              f.m_create_slot, static_cast< void* >( f.m_render_system ), reinterpret_cast< void* >( f.m_delete ), f.m_state, f.m_model, f.m_transform,
	              f.m_ok ? "ok" : "SHOT MATERIAL OFF" );
}

void n_shot_ghost::frame( const bool want, const float duration, const int* enemies, const int count )
{
	g_want          = want && g_fns.m_ok;
	const float now = n_materials::now( );

	for ( slot_t& slot : g_slots ) {
		if ( !slot.m_object.load( std::memory_order_relaxed ) || slot.m_dying )
			continue;
		const float left = ( std::max )( duration, 0.1f ) - ( now - slot.m_time );
		if ( !g_want || left <= 0.f )
			hide( slot );
		else
			slot.m_alpha.store( ( std::min )( left * 4.f, 1.f ), std::memory_order_relaxed );
	}

	C_CSPlayerPawn* const local = n_materials::local_pawn( );
	if ( !g_want || !local || !local->IsEntityAlive( ) ) {
		g_last_fired = -1;
		return;
	}
	/* pose on screen when we fired = the one the server rewinds to */
	const int fired = local->GetShotsFired( );
	if ( g_last_fired >= 0 && fired > g_last_fired ) {
		const unsigned int at = g_next_shot++ % k_shots;
		g_sent[ at ]          = now;
		auto& poses           = g_shots[ at ];
		poses.resize( static_cast< std::size_t >( count ) );
		for ( int i = 0; i < count; ++i )
			if ( !read_pose( enemies[ i ], poses[ i ] ) )
				poses[ i ].m_index = 0;
	}
	g_last_fired = fired;
}

void n_shot_ghost::on_hurt( void* event )
{
	if ( !g_want )
		return;
	C_BaseEntity* const local    = n_materials::local_pawn( );
	C_BaseEntity* const attacker = n_hud::from_handle( n_hud::event_pawn( event, "attacker" ) );
	C_BaseEntity* const victim   = n_hud::from_handle( n_hud::event_pawn( event, "userid" ) );
	if ( !local || attacker != local || !victim || victim == local || !victim->IsEntityPlayer( ) || victim->GetTeamNum( ) == local->GetTeamNum( ) )
		return;

	const int index      = EntitySystem::GetEntityIndex( victim );
	const int* const ms  = n_hud::field< int >( CCSPlayerController::GetLocalPlayer( ), "CCSPlayerController", "m_iPing" );
	const float rtt      = static_cast< float >( std::clamp( ms ? *ms : 0, 0, 500 ) ) / 1000.f;
	const int shot       = n_shot_pick::nearest( g_sent, k_shots, n_materials::now( ), rtt );
	const pose_t* chosen = nullptr;
	if ( shot >= 0 )
		for ( const pose_t& pose : g_shots[ shot ] )
			if ( pose.m_index == index )
				chosen = &pose;

	pose_t live;
	if ( !chosen && read_pose( index, live ) )
		chosen = &live;
	if ( chosen && g_pending.size( ) < 16 )
		g_pending.push_back( *chosen );
}

void n_shot_ghost::objects( )
{
	for ( slot_t& slot : g_slots ) {
		void* const object = slot.m_object.load( std::memory_order_relaxed );
		if ( !object || !slot.m_dying )
			continue;
		/* hidden one pass, deleted, then known to find( ) two more: a worker still holding it must not draw a plain copy */
		if ( ++slot.m_dying == 3 )
			seh_delete( &g_fns, object );
		else if ( slot.m_dying > 5 ) {
			slot.m_object.store( nullptr, std::memory_order_relaxed );
			slot.m_dying = 0;
			g_used.fetch_sub( 1, std::memory_order_relaxed );
		}
	}

	/* two hits on one victim in a frame: the later pose wins */
	for ( std::size_t i = 0; i < g_pending.size( ); ++i ) {
		bool later = false;
		for ( std::size_t k = i + 1; k < g_pending.size( ); ++k )
			later = later || g_pending[ k ].m_index == g_pending[ i ].m_index;
		if ( !later )
			spawn( g_pending[ i ] );
	}
	g_pending.clear( );
}

void n_shot_ghost::reset( )
{
	for ( slot_t& slot : g_slots ) {
		slot.m_alpha.store( 0.f, std::memory_order_relaxed );
		if ( void* const object = slot.m_object.exchange( nullptr ); object && slot.m_dying < 3 )
			seh_delete( &g_fns, object );
		slot.m_dying = 0;
	}
	g_used.store( 0, std::memory_order_relaxed );
	for ( int i = 0; i < k_shots; ++i ) {
		g_shots[ i ].clear( );
		g_sent[ i ] = 0.f;
	}
	g_pending.clear( );
	g_last_fired = -1;
	g_want       = false;
}

bool n_shot_ghost::find( const void* object, float& alpha )
{
	if ( !g_used.load( std::memory_order_relaxed ) )
		return false;
	for ( const slot_t& slot : g_slots ) {
		if ( slot.m_object.load( std::memory_order_acquire ) != object )
			continue;
		alpha = slot.m_alpha.load( std::memory_order_relaxed );
		return true;
	}
	return false;
}
