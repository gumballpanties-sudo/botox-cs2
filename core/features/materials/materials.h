#pragma once
#include "../features.h"
#include "../../menu/menu_deps.h"

#include <atomic>
#include <cstdint>

namespace n_materials
{
	/* CMeshDrawPrimitive_t ( scenesystem DrawArray 0x18007a540 reads +0x18 / +0x50; material +0x20 per offsets.md ) */
	struct draw_primitive_t {
		std::uint8_t m_pad0[ 0x18 ];
		void* m_scene_object;
		void* m_material;
		void* m_material2;
		std::uint8_t m_pad1[ 0x20 ];
		std::uint8_t m_rgba[ 4 ];
		std::uint8_t m_pad2[ 0x1c ];
	};
	static_assert( sizeof( draw_primitive_t ) == 0x70 && offsetof( draw_primitive_t, m_material ) == 0x20 && offsetof( draw_primitive_t, m_rgba ) == 0x50 );

	bool sane( std::uintptr_t p );
	const char* material_name( void* material );

	/* game thread only; both return the resource handle ( *handle = CMaterial2*, read it at use time ) */
	void** create_material( const char* name, const char* kv3 );
	void** load_material( const char* vmat );
	void* handle_material( void** handle );
	bool precache( const char* path, std::uint32_t type );
	void* particle_manager( );

	/* game thread: CGameParticleManager CreateEffect ( world attach ) / SetControlPoint / DestroyEffect. -1 = failed */
	int particle_create( const char* vpcf );
	void particle_point( int effect, int point, const Vector3D& at );
	void particle_destroy( int effect );
	/* SetControlPointEnt: binds a control point to an entity ( vpcf m_nAllowRenderControlPoint renders only for that player ) */
	bool particle_entity( int effect, int point, C_BaseEntity* entity );
	/* textures.cpp: remove decals on + this material is a decal / overlay ( render workers ) */
	bool hide_decal( void* material );
	bool decals_hidden( );

	/* scenesystem DrawArray ( world/scene.cpp hooks ), render workers: reads only atomics */
	void on_draw_array( draw_primitive_t* prims, int count );
	/* textures.cpp classify, cached: 0 world, 1 prop, -1 neither ( decal / glow / sky / player / weapon ... ) */
	int material_group( void* material );
	/* DrawSkyboxArray: swaps the sky material slot, returns the slot to put back ( nullptr = untouched ) */
	void** sky_swap( void* prims, int count, void*& original );

	/* textures.cpp */
	void textures_setup( );
	void textures_frame( bool restore );
	void textures_level_shutdown( );

	/* sheen.cpp */
	void sheen_setup( );
	void sheen_frame( bool restore );

	/* chams.cpp */
	using fn_draw_array_t = void*( __fastcall* )( void*, void*, void*, int, void*, void*, void*, void* );
	void chams_frame( bool restore );
	bool chams_any_enabled( );
	bool chams_wants_dual_pass( draw_primitive_t* prim );
	bool chams_paint_prim( draw_primitive_t* prim, bool occluded );
	bool chams_draw( fn_draw_array_t original, void* a1, void* a2, void* data, int count, void* a5, void* a6, void* a7, void* a8, void*& result );

	/* materials.cpp; event helpers = CGameEvent vtable[7] GetInt / [9] GetFloat with a murmur2 key */
	int event_int( void* event, const char* key );
	float event_float( void* event, const char* key );
	int local_slot( );
	float now( );
	C_CSPlayerPawn* local_pawn( );
	const char* class_name( C_BaseEntity* entity );
}
