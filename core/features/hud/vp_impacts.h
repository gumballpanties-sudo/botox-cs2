#pragma once
#include "hud.h"

/* velocity misc::impacts port ( visual port 12-07 unit impacts ): death sound, hit effect, bullet impact overlay / sparks,
   world hit marker classic / damage. particle tracer + death fade are driven by bullet tracers / death particles */
namespace n_vp_impacts
{
	/* game thread: every game event ( bullets.cpp bullets_event ) */
	void on_event( void* event, const char* name );
	/* game thread: once per frame ( bullets.cpp bullets_paint ) */
	void on_paint( );
	/* render thread ( hitmarker.cpp hit_render ) */
	void render( );
	/* level change ( bullets.cpp bullets_reset ) */
	void reset( );
	/* unload thread ( f_world::shutdown ): stop the async wav before its buffer is freed */
	void shutdown( );
	/* game thread ( bullets.cpp, tracer style particle ) */
	void particle_tracer( const Vector3D& from, const Vector3D& to, const c_color& color, float life );
	/* game thread ( kill_effects.cpp, death particles type fade ) */
	void death_effect( C_BaseEntity* victim, const c_color& color );
}
