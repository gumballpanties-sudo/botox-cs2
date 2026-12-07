#include "features.h"

#define BOTOX_FOR_EACH_MODULE( call ) \
	f_world::call;                    \
	f_esp::call;                      \
	f_aimbot::call;                   \
	f_screen::call;                   \
	f_skins::call;                    \
	f_misc::call;                     \
	f_hud::call;                      \
	f_indicators::call;               \
	f_move::call;                     \
	f_practice::call;                 \
	f_chud::call;                     \
	f_oldhuds::call;                  \
	f_materials::call;                \
	f_sfmoi::call;                    \
	f_view::call;                     \
	f_extras::call;

void Features::Setup( ) { BOTOX_FOR_EACH_MODULE( setup( ) ) }
void Features::Shutdown( ) { BOTOX_FOR_EACH_MODULE( shutdown( ) ) Prediction::NetRestore( ); }
void Features::OnFrameStage( int stage ) { BOTOX_FOR_EACH_MODULE( on_frame_stage( stage ) ) }
void Features::OnOverrideView( CViewSetup* setup ) { BOTOX_FOR_EACH_MODULE( on_override_view( setup ) ) }
void Features::OnPaint( ) { BOTOX_FOR_EACH_MODULE( on_paint( ) ) }
void Features::OnRender( ImDrawList* list ) { BOTOX_FOR_EACH_MODULE( on_render( list ) ) }
void Features::OnCreateMove( CUserCmd* cmd ) { BOTOX_FOR_EACH_MODULE( on_create_move( cmd ) ) }
void Features::OnEvent( void* event, const char* name ) { BOTOX_FOR_EACH_MODULE( on_event( event, name ) ) }
void Features::OnLevelInit( const char* map ) { BOTOX_FOR_EACH_MODULE( on_level_init( map ) ) }
void Features::OnLevelShutdown( ) { BOTOX_FOR_EACH_MODULE( on_level_shutdown( ) ) Prediction::NetRestore( ); }
