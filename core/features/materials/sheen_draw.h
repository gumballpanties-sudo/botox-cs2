#pragma once

struct ID3D11DeviceContext;

namespace n_fx
{
	struct frame_t;
}

namespace n_draw_hook
{
	struct redraw_t;
}

/* weapon sheen = tf2 weapon_sheen_pass 1:1 ( cubemap_sheen001 reflection x tint x 10 under the animatedsheen0 frame, mask uv from the
   model space position on the longest bounds axis, src alpha / inv src alpha ). the sheen prims get a marker mat ( 32x4 g_tColor + 4x32
   g_tMask1 ), the draw hook swaps csgo_effects' shaders on those draws for own ones that read the vertex position before the bone
   transform. bounds = MAX blend of every sheen vertex into a 2x1 target, cleared on weapon change. textures = botox-assets sheen/ */
namespace n_sheen_draw
{
	// game thread, every frame. on = sheen wanted ( first on fetches the textures ). tint = rgba 0..1 ( a = opacity, normal blend only ),
	// normal = botox-tf2 normal blend ( saturated env at env strength ), else stock tf2 ( env x 10 )
	void publish( bool on, float delay, const float ( &tint )[ 4 ], bool normal, float env );

	// render workers, GeneratePrimitives matched a hud weapon: owner change = bounds restart, count feeds the marker scan budget
	void generated( int owner );

	// game thread: draw hook in + marker not given up on = sheen prims use the marker mat, else the old uv band mat
	bool ok( );

	// game thread: loose marker vtex_c written once, resource path ( .vtex ), nullptr = write failed. mask = the 4x32 one
	const char* marker_texture( bool mask );

	// render thread, screen chain ( n_fx::g_lock + state guard held )
	void run( n_fx::frame_t& frame );
	void release( );

	// draw hook, any recording thread: true = was a sheen draw, drawn here with own shaders ( caller skips the game's )
	bool replace( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw );
}
