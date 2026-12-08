#pragma once
#include <string>

struct ImDrawList;

/* Mori map visuals ( map collision / player clips / seams + geometry info ) on botox paint -> render */
namespace n_vp_mapgeo
{
	/* game thread, every paint ( also while unloading: closes the open resource file there ) */
	void on_paint( );
	/* render thread */
	void on_render( ImDrawList* list );
	/* game thread hooks */
	void on_level_init( const char* map );
	void on_level_shutdown( );
	/* unload thread: joins the decode worker */
	void shutdown( );
	/* menu: runtime status line ( Mori map_visual_controls snapshot message ) */
	std::string status( );
}
