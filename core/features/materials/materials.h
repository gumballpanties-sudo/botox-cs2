#pragma once
#include "../features.h"
#include "../../menu/menu_deps.h"

#include <atomic>
#include <cstdint>
#include <string>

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

	/* CMeshPrimitiveOutputBuffer ( ZOPA c_mesh_primitive_output_buffer, 0x28 ): checked like ZOPA before every use */
	struct output_buffer_t {
		draw_primitive_t* m_array;
		int m_capacity;
		int m_size;
		int m_overflow_size;
		int m_reserved;
		draw_primitive_t* m_overflow;
		int m_overflow_capacity;
		int m_flags;

		int count( ) const
		{
			if ( m_size < 0 || m_overflow_size < 0 || m_capacity < 0 || m_overflow_capacity < 0 || m_size > m_capacity ||
			     m_overflow_size > m_overflow_capacity || ( m_size && !m_array ) || ( m_overflow_size && !m_overflow ) || m_size > ( 1 << 20 ) - m_overflow_size )
				return -1;
			return m_size + m_overflow_size;
		}

		draw_primitive_t* at( const int index ) const
		{
			return index < m_size ? &m_array[ index ] : &m_overflow[ index - m_size ];
		}
	};
	static_assert( sizeof( output_buffer_t ) == 0x28 );

	/* m_pDuplicateDispatchPrimitives ( output buffer +0x8e8 ), CUtlVector count +0, memory +8, capacity +0x10 */
	struct prim_vector_t {
		int m_size;
		int m_pad;
		draw_primitive_t* m_memory;
		int m_capacity;
	};
	/* sheen.cpp, seh: nullptr = none / insane */
	prim_vector_t* dispatch_prims( output_buffer_t* buffer );
	int buffer_count( output_buffer_t* buffer );

	/* CAnimatableSceneObjectDesc vtable[4] GeneratePrimitives */
	using fn_generate_t = void*( __fastcall* )( void*, void*, void*, output_buffer_t* );

	/* chams.cpp */
	void chams_frame( bool restore );
	// menu esp preview ( own renderer ): enemy chams layers of one side, count 0 = enemy chams off / none. style 0 = original look recoloured,
	// >= 1 = 1 + material style ( chams.cpp e_chams_mat_style order )
	struct chams_layer_t {
		int style;
		std::uint32_t rgba; // r | g << 8 | b << 16 | a << 24
	};
	void chams_preview_layers( bool occluded, chams_layer_t* out, int& count );
	// kv3 text the game gets for a material style ( e_chams_mat_style, not + 1 ), pure: any thread
	std::string chams_preview_material( int style, bool occluded, bool opaque );
	// esp players with internal glow ( game thread, every paint, n = 0 clears ): pawn entity index, esp visibility, distance fade
	struct inner_glow_target_t {
		int index;
		bool visible;
		float fade;
	};
	void chams_inner_glow( const inner_glow_target_t* targets, int n );
	/* render workers: owner = scene object owner entity index. true = drew the object's layers ( caller skips its own generate ) */
	bool chams_generate( fn_generate_t original, void* desc, void* object, void* view, output_buffer_t* buffer, int owner, void*& result );

	/* render workers: object = a frozen shot pose ( shot_ghost.h ), drawn with the shot layers. true = ours, caller skips its own generate */
	bool chams_ghost( fn_generate_t original, void* desc, void* object, void* view, output_buffer_t* buffer, void*& result );

	/* render workers, before the game sorts a layer's prims: occluded chams passes + what paints over them go to the end in order.
	   returns how many, the game sorts the rest */
	int chams_order( draw_primitive_t* prims, int count );

	/* materials.cpp; event helpers = CGameEvent vtable[7] GetInt / [9] GetFloat with a murmur2 key */
	int event_int( void* event, const char* key );
	float event_float( void* event, const char* key );
	int local_slot( );
	float now( );
	C_CSPlayerPawn* local_pawn( );
	const char* class_name( C_BaseEntity* entity );
}
