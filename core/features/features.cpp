#include "features.h"
#include "../menu/menu_deps.h"
#include "../utils/perf.h"

#define BOTOX_MODULE_LIST( X, call ) \
	X( f_world, call )               \
	X( f_esp, call )                 \
	X( f_aimbot, call )              \
	X( f_screen, call )              \
	X( f_skins, call )               \
	X( f_misc, call )                \
	X( f_hud, call )                 \
	X( f_indicators, call )          \
	X( f_move, call )                \
	X( f_practice, call )            \
	X( f_chud, call )                \
	X( f_oldhuds, call )             \
	X( f_materials, call )           \
	X( f_sfmoi, call )               \
	X( f_view, call )                \
	X( f_extras, call )

#define BOTOX_CALL( module, call )                \
	{                                             \
		PERF_SCOPE( #module "::" #call );          \
		module::call;                             \
	}
#define BOTOX_EJECT_STEP( module, call )                         \
	MESSAGE_INFO( "[eject] %s::%s ...", #module, #call );        \
	module::call;                                                \
	MESSAGE_INFO( "[eject] %s::%s ok", #module, #call );
#define BOTOX_FOR_EACH_MODULE( call ) BOTOX_MODULE_LIST( BOTOX_CALL, call )

void Features::Setup( ) { BOTOX_FOR_EACH_MODULE( setup( ) ) }
void Features::Shutdown( )
{
	BOTOX_MODULE_LIST( BOTOX_EJECT_STEP, shutdown( ) )
	Prediction::NetRestore( );
	MESSAGE_INFO( "[eject] Features::Shutdown done" );
}
void Features::OnFrameStage( int stage )
{
	/* eject crash hunt: game thread restores run in the first frame stages after m_unloading */
	static int s_eject_calls = 0;
	if ( g_ctx.m_unloading && s_eject_calls < 24 ) {
		MESSAGE_INFO( "[eject] frame stage %d ( call %d )", stage, ++s_eject_calls );
		BOTOX_MODULE_LIST( BOTOX_EJECT_STEP, on_frame_stage( stage ) )
		return;
	}
	BOTOX_FOR_EACH_MODULE( on_frame_stage( stage ) )
}
void Features::OnOverrideView( CViewSetup* setup ) { BOTOX_FOR_EACH_MODULE( on_override_view( setup ) ) }
void Features::OnPaint( ) { BOTOX_FOR_EACH_MODULE( on_paint( ) ) }
void Features::OnRender( ImDrawList* list ) { BOTOX_FOR_EACH_MODULE( on_render( list ) ) }
void Features::OnCreateMove( CUserCmd* cmd ) { BOTOX_FOR_EACH_MODULE( on_create_move( cmd ) ) }
void Features::OnEvent( void* event, const char* name ) { BOTOX_FOR_EACH_MODULE( on_event( event, name ) ) }
void Features::OnLevelInit( const char* map ) { BOTOX_FOR_EACH_MODULE( on_level_init( map ) ) }
void Features::OnLevelShutdown( ) { BOTOX_FOR_EACH_MODULE( on_level_shutdown( ) ) Prediction::NetRestore( ); }
