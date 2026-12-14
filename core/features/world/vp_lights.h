#pragma once
#include <cstdint>

/* amphs dynamic light ( visual port 12-14 ): own lights in the client dynamic light manager,
   32 keyed entries of 0x50 at manager+0x18, alloc( manager, key, 0 ) = find / reset entry ( 0x180ae0600 ) */
namespace n_vp_lights
{
	struct pool_t {
		std::uintptr_t m_manager = 0;
		bool m_ok                = false;
	};

	/* game thread. false = pattern or manager missing ( logged once ) */
	bool pool( pool_t& out );
	/* game thread: entry for key ( zeroed + scene object released when new ), 0 = failed */
	std::uintptr_t alloc( const pool_t& pool, std::uint32_t key );
	/* game thread: entry still ours */
	bool owns( std::uintptr_t entry, std::uint32_t key );
	/* game thread: re-alloc the key = the engine drops the entry's scene object */
	void retire( const pool_t& pool, std::uintptr_t entry, std::uint32_t key );
	/* game thread: pos +0x04, radius +0x10, RGBExp32 +0x14, die time +0x18, decay +0x1c. false = write faulted */
	bool write( std::uintptr_t entry, const float pos[ 3 ], float radius, std::uint32_t packed, float die );
	/* entry +0x48 */
	std::uintptr_t scene_object( std::uintptr_t entry );
	/* client light GameTime ( 0x18075c400 ) */
	float curtime( );
	bool valid_ptr( std::uintptr_t p );

	/* f_world::on_frame_stage ( handles m_unloading itself ): stage 6 = dlight */
	void on_frame_stage( int stage );
	/* scenesystem DrawLightScene detour ( world/scene.cpp hk_draw_light ), before the original, render workers */
	void on_draw_light( std::uintptr_t object );
	void on_level_init( const char* map );
	void on_level_shutdown( );
}
