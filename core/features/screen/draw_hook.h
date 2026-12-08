#pragma once

struct ID3D11DeviceContext;

/* d3d11 DrawIndexed [ 12 ] / DrawIndexedInstanced [ 20 ] inline hooks ( immediate + deferred vtables ), shared: weapon sheen swaps the
   shaders of its own draws ( before ), inner glow redraws its marker draws into a mask ( after ) */
namespace n_draw_hook
{
	// the hooked call with its args: runs the game's draw again on the current pipeline
	struct redraw_t {
		void ( *m_fn )( const void* );
		const void* m_self;
		void operator( )( ) const { m_fn( m_self ); }
	};

	// render thread, screen chain ( n_fx device known ). first call hooks, later ones return that result
	bool install( );

	// unload: hooks off, running detours waited out. idempotent
	void release( );
}
