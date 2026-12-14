#pragma once
#include "../../../valve/math/math.h"

#include <cstddef>
#include <vector>

struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

namespace n_fx
{
	struct frame_t;
}

namespace n_draw_hook
{
	struct redraw_t;
}

/* botox csgo internal player glow ( player_stencil.cpp inner passes ) on cs2. csgo read the player mask out of the engine glow stencil;
   cs2 has none, so the chams inner pass draws an invisible marker mat, a d3d11 DrawIndexed hook spots it by its 32x2 / 2x32 texture
   and redraws that mesh into an own mask ( r = visible class, g = occluded ). Present runs the csgo shaders over it */
namespace n_inner_glow
{
	struct capsule_t {
		Vector3D a, b;
		float radius;
	};

	// game thread, esp paint: settings + bones mode capsules ( world ), targets this frame per class ( visible / occluded )
	void publish( const std::vector< capsule_t >& capsules, int visible, int occluded );

	// render thread, screen chain ( g_lock + state guard held ): hook install, composite onto the back buffer, mask clear
	void run( n_fx::frame_t& frame );
	void release( );
	// Menu render thread owns overlay until preview teardown.
	ID3D11ShaderResourceView* preview_overlay( ID3D11ShaderResourceView* agent, unsigned int width, unsigned int height, float split );
	void release_preview( );

	// draw hook in, mask makeable, class marker not given up on: chams draws the marker mat, else the fresnel core mat ( old look )
	bool marker_ok( bool occluded );

	// game thread: loose marker vtex_c written once, resource path ( .vtex ) per class, nullptr = write failed
	const char* marker_texture( bool occluded );

	// game\csgo relative file ( "materials/botox/x.vtex_c" ), rewritten only when the bytes differ. false = write failed
	bool write_loose( const char* name, const unsigned char* data, std::size_t size );

	// draw hook, any recording thread, after the game's draw ran
	void after_draw( ID3D11DeviceContext* context, const n_draw_hook::redraw_t& redraw );
}
