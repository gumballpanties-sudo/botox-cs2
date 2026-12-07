#include "solace_vars.h"
#include "mori_ps/ps_vars.h"
#include "mori_tb/knobs.h"
#include "mori_strafe/mori_strafe.h"
#include "mori_fr/options.h"

#include "../practice/practice.h"
#include "../../config/variables.h"

#include <algorithm>
#include <cstring>

namespace
{
	bool On( std::uint32_t var ) { return GET_VARIABLE( var, bool ); }

	float Flt( std::uint32_t var, float lo, float hi ) { return std::clamp( GET_VARIABLE( var, float ), lo, hi ); }

	int Int( std::uint32_t var, int lo, int hi ) { return std::clamp( GET_VARIABLE( var, int ), lo, hi ); }

	void Bind( Keybind& out, std::uint32_t var ) { out.Active = n_practice::bind_active( GET_VARIABLE( var, key_bind_t ) ); }

	void Color( int ( &out )[ 4 ], std::uint32_t var )
	{
		const c_color& color = GET_VARIABLE( var, c_color );
		for ( int i = 0; i < 4; i++ )
			out[ i ] = color[ i ];
	}
}

void SolaceVars::Sync( )
{
	using namespace Variables::Misc;

	SafeMode = On( g_variables.m_safe_mode );

	Bhop          = On( g_variables.m_mv_bhop );
	BhopKey.Active = true;
	AutoStrafe    = On( g_variables.m_mv_air_strafe );
	Bind( AutoStrafeKey, g_variables.m_mv_air_strafe_key );
	JumpBug       = On( g_variables.m_mv_jump_bug );
	Bind( JumpBugKey, g_variables.m_mv_jump_bug_key );

	EdgeBug = On( g_variables.m_mv_edge_bug );
	Bind( EdgeBugKey, g_variables.m_mv_edge_bug_key );
	PredictionTicks      = Int( g_variables.m_mv_prediction_ticks, 4, 64 );

	PixelSurfRecode = On( g_variables.m_mv_pixel_surf );
	Bind( PixelSurfRecodeKey, g_variables.m_mv_pixel_surf_key );
	MoriPs::StrafeToEdge = On( g_variables.m_mv_pixel_surf_strafe_to_edge );
	MoriPs::AlwaysStrafe = On( g_variables.m_mv_pixel_surf_always_strafe );
	MoriPs::SpeedBoost   = On( g_variables.m_mv_pixel_surf_speed_boost );
	MoriPs::LookAhead    = On( g_variables.m_mv_pixel_surf_look_ahead );
	MoriPs::SearchAngle  = Flt( g_variables.m_mv_pixel_surf_search_angle, 0.f, 180.f );
	MoriPs::HitPoint     = On( g_variables.m_mv_pixel_surf_hit_point );
	Color( MoriPs::HitPointColor, g_variables.m_mv_pixel_surf_hit_point_color );
	MoriPs::SearchSteps  = Int( g_variables.m_mv_pixel_surf_search_steps, 1, 128 );
	MoriPs::CpuMs        = Flt( g_variables.m_mv_pixel_surf_cpu_ms, 0.2f, 8.f );
	MoriPs::Intervals    = Int( g_variables.m_mv_pixel_surf_trace_allowance, 64, 4096 );

	TextureBug = On( g_variables.m_mv_texture_bug );
	Bind( TextureBugKey, g_variables.m_mv_texture_bug_key );
	MoriTb::SearchMs   = Flt( g_variables.m_mv_texture_bug_search_ms, 0.5f, 50.f );
	MoriTb::AutoCrouch = On( g_variables.m_mv_texture_bug_auto_crouch );

	RiseBug = On( g_variables.m_mv_rise_bug );
	Bind( RiseBugKey, g_variables.m_mv_rise_bug_key );
	RiseBugVisualise = On( g_variables.m_mv_rise_bug_visualise );
	RiseBugSimple    = On( g_variables.m_mv_rise_bug_simple );
	RiseBugDistance  = Int( g_variables.m_mv_rise_bug_distance, 100, 2000 );
	RiseBugMinLength = Int( g_variables.m_mv_rise_bug_min_length, 0, 500 );

	HeadSurf = On( g_variables.m_mv_head_surf );
	Bind( HeadSurfKey, g_variables.m_mv_head_surf_key );
	HeadSurfMode        = std::clamp( GET_VARIABLE( g_variables.m_mv_head_surf_mode, int ), 0, 1 );
	HeadSurfDuckPose    = On( g_variables.m_mv_head_surf_duck_pose );
	HeadSurfAccel       = On( g_variables.m_mv_head_surf_accel );
	HeadSurfAssist      = On( g_variables.m_mv_head_surf_assist );
	HeadSurfAssistFov   = Flt( g_variables.m_mv_head_surf_assist_fov, 1.f, 180.f );
	HeadSurfAssistTicks = Int( g_variables.m_mv_head_surf_assist_ticks, 0, 64 );
	HeadSurfVisualise = On( g_variables.m_mv_head_surf_visualise );
	HeadSurfLines     = On( g_variables.m_mv_head_surf_lines );
	HeadSurfSimple    = On( g_variables.m_mv_head_surf_simple );
	HeadSurfDistance  = Int( g_variables.m_mv_head_surf_distance, 100, 2000 );
	HeadSurfReverseBrake = On( g_variables.m_mv_head_surf_reverse_brake );

	LegSurf = On( g_variables.m_mv_leg_surf );
	Bind( LegSurfKey, g_variables.m_mv_leg_surf_key );
	LegSurfDuckPose    = On( g_variables.m_mv_leg_surf_duck_pose );
	LegSurfAccel       = On( g_variables.m_mv_leg_surf_accel );
	LegSurfAssist      = On( g_variables.m_mv_leg_surf_assist );
	LegSurfAssistFov   = Flt( g_variables.m_mv_leg_surf_assist_fov, 1.f, 180.f );
	LegSurfAssistTicks = Int( g_variables.m_mv_leg_surf_assist_ticks, 0, 64 );
	LegSurfVisualise   = On( g_variables.m_mv_leg_surf_visualise );
	MoriAs::Type = std::clamp( GET_VARIABLE( g_variables.m_mv_air_strafe_type, int ), 0, 1 );

	MoriAs::Enabled         = On( g_variables.m_mv_air_stuck );
	Bind( MoriAs::Key, g_variables.m_mv_air_stuck_key );
	MoriAs::Silent          = On( g_variables.m_mv_air_stuck_silent );
	MoriAs::HitNotification = On( g_variables.m_mv_air_stuck_hit_notification );
	MoriAs::SearchMs        = Flt( g_variables.m_mv_air_stuck_search_ms, 0.5f, 50.f );

	MoriFr::Enabled     = On( g_variables.m_mv_fireman );
	MoriFr::SidesOnly   = On( g_variables.m_mv_fireman_sides_only );
	MoriFr::CrouchJump  = On( g_variables.m_mv_fireman_crouch_jump );
	MoriFr::Approach    = On( g_variables.m_mv_fireman_approach );
	MoriFr::Diagnostics = On( g_variables.m_mv_fireman_diagnostics );
}
