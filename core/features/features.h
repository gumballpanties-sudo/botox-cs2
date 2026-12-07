#pragma once

#include "../hooks/hooks.h"

#include "../../valve/globals.h"

#include "../../valve/functions/bone_system.h"
#include "../../valve/functions/hitbox_system.h"

#include "prediction/prediction.h"

struct ImDrawList;
class CViewSetup;
class CUserCmd;

// every f_<domain> module implements this same set; Features fans each hook out to all of them
#define BOTOX_FEATURE_MODULE_API                         \
	void setup( );                                       \
	void shutdown( );                                    \
	void on_frame_stage( int stage );                    \
	void on_override_view( CViewSetup* setup );          \
	void on_paint( );                                    \
	void on_render( ImDrawList* list );                  \
	void on_create_move( CUserCmd* cmd );                \
	void on_event( void* event, const char* name );      \
	void on_level_init( const char* map );               \
	void on_level_shutdown( );

namespace f_world { BOTOX_FEATURE_MODULE_API }
namespace f_esp { BOTOX_FEATURE_MODULE_API }
namespace f_aimbot { BOTOX_FEATURE_MODULE_API }
namespace f_screen { BOTOX_FEATURE_MODULE_API }
namespace f_skins { BOTOX_FEATURE_MODULE_API }
namespace f_misc { BOTOX_FEATURE_MODULE_API }
namespace f_hud { BOTOX_FEATURE_MODULE_API }
namespace f_move { BOTOX_FEATURE_MODULE_API }
namespace f_practice { BOTOX_FEATURE_MODULE_API }
namespace f_indicators { BOTOX_FEATURE_MODULE_API }
namespace f_chud { BOTOX_FEATURE_MODULE_API }
namespace f_oldhuds { BOTOX_FEATURE_MODULE_API }
namespace f_materials { BOTOX_FEATURE_MODULE_API }
namespace f_sfmoi { BOTOX_FEATURE_MODULE_API }
namespace f_view { BOTOX_FEATURE_MODULE_API }
namespace f_extras { BOTOX_FEATURE_MODULE_API }

class Features {
public:
	static void Setup( );
	static void Shutdown( );
	// game thread, before original FSN
	static void OnFrameStage( int stage );
	// game thread, after original OverrideView
	static void OnOverrideView( CViewSetup* setup );
	// game thread, between RenderStackSystem::ClearDrawData and SwapDrawData
	static void OnPaint( );
	// render thread: never read game-thread state here, only snapshots made in OnPaint
	static void OnRender( ImDrawList* list );
	// game thread, after original CreateMove, before Prediction::Run
	static void OnCreateMove( CUserCmd* cmd );
	static void OnEvent( void* event, const char* name );
	static void OnLevelInit( const char* map );
	static void OnLevelShutdown( );
};
