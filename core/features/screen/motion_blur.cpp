#include "fx.h"
#include "motion_blur_math.h"

#include "../../config/variables.h"
#include "../../../valve/math/math.h"

#include <chrono>

namespace
{
	namespace math = n_motion_blur_math;

	double seconds( )
	{
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	struct snapshot_t {
		double m_time = 0.0;
		float m_classic[ 4 ]{ };
		bool m_blend      = false;
		unsigned m_cuts   = 0; /* teleports seen: history must not carry across one */
		float m_eye[ 3 ]{ };
	};

	std::mutex g_snapshot_lock{ };
	snapshot_t g_snapshot{ };

	/* game thread */
	math::classic_t g_classic{ };
	math::camera_t g_last_camera{ };
	double g_last_time = 0.0;
	unsigned g_cuts    = 0;

	/* render thread */
	n_fx::target_t g_source{ }, g_out{ };
	n_fx::target_t g_history[ 2 ]{ };
	int g_front       = 0;
	bool g_history_ok = false;
	unsigned g_seen_cuts = 0;
	double g_last_blend  = 0.0;
	float g_last_weight  = 0.f;

	math::vp_history_t g_vp_history{ };
	float g_frame_view_proj[ 4 ][ 4 ]{ };
	bool g_frame_view_proj_ok = false;
	bool g_streak_ok        = false;
	unsigned g_streak_cuts  = 0;

	const std::string k_depth_ms = std::string( "#define MS 1\n" ) + math::k_depth_shader;
	const std::string k_blend_gun    = std::string( "#define GUN 1\n" ) + math::k_blend_shader;
	const std::string k_blend_gun_ms = std::string( "#define GUN 1\n#define MS 1\n" ) + math::k_blend_shader;

	/* view proj recorded with this frame, else live */
	bool frame_view_proj( float out[ 4 ][ 4 ] )
	{
		if ( g_frame_view_proj_ok ) {
			std::memcpy( out, g_frame_view_proj, sizeof( float ) * 16 );
			return true;
		}
		const auto* const matrix = Math::ViewMatrix( );
		if ( !matrix )
			return false;
		std::memcpy( out, *matrix, sizeof( float ) * 16 );
		return true;
	}

	/* the frame's depth + view proj, fetched once and shared by streak and blend. view = nullptr srv when missing */
	struct scene_t {
		n_scene_depth::view_t m_depth{ };
		float m_view_proj[ 4 ][ 4 ]{ };
		bool m_ok = false;
	};

	/* game target may be an srgb view or a format we must not write through: blur into our own raw target, copy the bits back */
	bool pass( n_fx::frame_t& frame, const char* body, const float* constants, const int rows )
	{
		ID3D11PixelShader* const shader = n_fx::pixel_shader( body );
		if ( !shader )
			return false;

		ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
		if ( !input || !g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) )
			return false;

		n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input }, constants, static_cast< UINT >( rows ) );
		frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
		return true;
	}

	/* every pixel streaked along its own motion since the last frame ( scene depth + last frame's view proj ): fills the gaps between blended frames */
	bool streak( n_fx::frame_t& frame, const snapshot_t& snapshot, const scene_t& scene, const double now )
	{
		if ( !scene.m_ok )
			return false;
		const float( &view_proj )[ 4 ][ 4 ] = scene.m_view_proj;

		const float strength = std::max( GET_VARIABLE( g_variables.m_true_motion_blur_camera, float ), 0.f );
		if ( !g_streak_ok || snapshot.m_cuts != g_streak_cuts )
			g_vp_history.clear( );
		const int picked   = g_vp_history.pick( now, strength / 120.0 );
		const double gap   = picked >= 0 ? now - g_vp_history.m_time[ picked ] : 0.0;
		const bool history = picked >= 0 && gap > 0.0 && gap < 0.1;
		if ( picked >= 0 && !history )
			g_vp_history.clear( );
		float last[ 4 ][ 4 ];
		std::memcpy( last, history ? g_vp_history.m_vp[ picked ] : view_proj, sizeof( last ) );
		g_vp_history.push( now, view_proj );
		g_streak_cuts = snapshot.m_cuts;
		g_streak_ok   = true;

		const int debug = std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_debug, int ), 0, 2 );
		if ( !history && !debug )
			return false;
		if ( !history )
			std::memcpy( last, view_proj, sizeof( last ) );

		math::depth_settings_t set{ };
		set.m_scale     = history ? math::streak_scale( static_cast< float >( gap ), GET_VARIABLE( g_variables.m_true_motion_blur_camera, float ) ) : 0.f;
		set.m_max_px    = std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_max, float ), 0.005f, 0.2f ) * static_cast< float >( frame.m_height );
		set.m_gun_range = GET_VARIABLE( g_variables.m_true_motion_blur_gun, float );
		set.m_taps      = GET_VARIABLE( g_variables.m_true_motion_blur_samples, int );
		set.m_debug     = debug;
		set.m_gun_streak = GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) ? GET_VARIABLE( g_variables.m_true_motion_blur_vm_streak, float ) : 0.f;
		if ( set.m_scale <= 0.f && !debug )
			return false;

		const n_scene_depth::view_t& depth = scene.m_depth;
		bool drawn = false;
		float block[ math::k_depth_rows ][ 4 ];
		ID3D11PixelShader* const shader = n_fx::pixel_shader( depth.m_samples > 1 ? k_depth_ms : std::string( math::k_depth_shader ) );
		if ( shader && math::depth_constants( view_proj, last, snapshot.m_eye, static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ),
		                                      static_cast< float >( depth.m_width ), static_cast< float >( depth.m_height ), set, block ) ) {
			ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
			if ( input && g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) ) {
				n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv },
				            block[ 0 ], math::k_depth_rows );
				frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
				drawn = true;
			}
		}
		return drawn;
	}

	/* fp32 history: 8 / 16 bit lerp rounds back to the old value at high weights = ghost that never fades */
	bool blend( n_fx::frame_t& frame, const snapshot_t& snapshot, const scene_t& scene, const double now )
	{
		/* gun mask needs depth: no depth this frame = plain blend, gun takes the world trail */
		float block[ math::k_blend_rows ][ 4 ]{ };
		const bool gun = GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) && scene.m_ok;
		if ( gun ) {
			math::depth_settings_t set{ };
			set.m_gun_range = GET_VARIABLE( g_variables.m_true_motion_blur_gun, float );
			if ( !math::depth_constants( scene.m_view_proj, scene.m_view_proj, snapshot.m_eye, static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ),
			                             static_cast< float >( scene.m_depth.m_width ), static_cast< float >( scene.m_depth.m_height ), set, block ) )
				return false;
		}

		ID3D11PixelShader* const blend_shader   = n_fx::pixel_shader( !gun ? std::string( math::k_blend_shader ) : scene.m_depth.m_samples > 1 ? k_blend_gun_ms : k_blend_gun );
		ID3D11PixelShader* const resolve_shader = n_fx::pixel_shader( math::k_resolve_shader );
		if ( !blend_shader || !resolve_shader )
			return false;

		ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
		if ( !input || !g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) )
			return false;

		for ( n_fx::target_t& history : g_history ) {
			if ( history.m_width != frame.m_width || history.m_height != frame.m_height )
				g_history_ok = false;
			if ( !history.ensure( frame.m_device, frame.m_width, frame.m_height, DXGI_FORMAT_R32G32B32A32_FLOAT ) )
				return false;
		}

		const double gap = now - g_last_blend;
		if ( gap > 0.1 || snapshot.m_cuts != g_seen_cuts )
			g_history_ok = false;
		g_last_blend = now;
		g_seen_cuts  = snapshot.m_cuts;

		const float trail    = std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_shutter, float ), 0.f, 100.f ) * 0.001f;
		const float vm_trail = gun ? std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_vm_trail, float ), 0.f, 100.f ) * 0.001f : trail;
		g_last_weight        = g_history_ok ? math::blend_weight( static_cast< float >( gap ), trail ) : 0.f;
		const float vm_weight = g_history_ok ? math::blend_weight( static_cast< float >( gap ), vm_trail ) : 0.f;

		math::blend_constants( g_last_weight, vm_weight, GET_VARIABLE( g_variables.m_true_motion_blur_gamma, float ), g_history_ok, block );

		n_fx::target_t& back_history = g_history[ g_front ];
		n_fx::target_t& next_history = g_history[ g_front ^ 1 ];
		n_fx::draw( blend_shader, next_history.m_rtv, frame.m_width, frame.m_height,
		            { input, back_history.m_srv, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, gun ? scene.m_depth.m_srv : nullptr }, block[ 0 ],
		            math::k_blend_rows );
		n_fx::draw( resolve_shader, g_out.m_rtv, frame.m_width, frame.m_height, { input, next_history.m_srv }, block[ 0 ], math::k_blend_rows );
		frame.m_context->CopyResource( frame.m_back, g_out.m_texture );

		g_front ^= 1;
		g_history_ok = true;
		return true;
	}
}

void n_motion_blur::set_view_proj( const float ( *view_proj )[ 4 ] )
{
	g_frame_view_proj_ok = view_proj != nullptr;
	if ( view_proj )
		std::memcpy( g_frame_view_proj, view_proj, sizeof( g_frame_view_proj ) );
}

bool n_motion_blur::wants_depth( )
{
	return GET_VARIABLE( g_variables.m_true_motion_blur, bool ) &&
	       ( GET_VARIABLE( g_variables.m_true_motion_blur_depth, bool ) || GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) );
}

bool n_motion_blur::wanted( )
{
	return GET_VARIABLE( g_variables.m_motion_blur, bool ) || GET_VARIABLE( g_variables.m_true_motion_blur, bool );
}

float n_motion_blur::last_weight( )
{
	return g_last_weight;
}

void n_motion_blur::preload( )
{
	n_fx::prefetch( math::k_classic_shader );
	n_fx::prefetch( math::k_blend_shader );
	n_fx::prefetch( math::k_resolve_shader );
	n_fx::prefetch( math::k_depth_shader );
	n_fx::prefetch( k_depth_ms );
	n_fx::prefetch( k_blend_gun );
	n_fx::prefetch( k_blend_gun_ms );
}

void n_motion_blur::on_override_view( const float origin[ 3 ], const float angles[ 3 ], const float fov )
{
	const double now = seconds( );

	math::camera_t camera{ };
	std::memcpy( camera.m_origin, origin, sizeof( camera.m_origin ) );
	std::memcpy( camera.m_angles, angles, sizeof( camera.m_angles ) );
	camera.m_fov    = fov;
	camera.m_aspect = n_fx::g_aspect.load( );

	/* second OverrideView of the same frame: its zero delta would wipe the blur */
	if ( now - g_last_time < 0.0005 && !std::memcmp( &camera, &g_last_camera, sizeof( camera ) ) )
		return;

	const float step[ 3 ] = { origin[ 0 ] - g_last_camera.m_origin[ 0 ], origin[ 1 ] - g_last_camera.m_origin[ 1 ], origin[ 2 ] - g_last_camera.m_origin[ 2 ] };
	if ( math::dot3( step, step ) > 128.f * 128.f )
		++g_cuts;

	g_last_time   = now;
	g_last_camera = camera;

	snapshot_t snapshot{ };
	snapshot.m_time = now;

	if ( GET_VARIABLE( g_variables.m_motion_blur, bool ) ) {
		math::classic_settings_t set{ };
		set.m_forward            = GET_VARIABLE( g_variables.m_motion_blur_forward, bool );
		set.m_strength           = GET_VARIABLE( g_variables.m_motion_blur_strength, float );
		set.m_rotation_intensity = GET_VARIABLE( g_variables.m_motion_blur_rotation_intensity, float );
		set.m_falling_intensity  = GET_VARIABLE( g_variables.m_motion_blur_falling_intensity, float );
		set.m_roll_intensity     = GET_VARIABLE( g_variables.m_motion_blur_roll_intensity, float );
		set.m_falling_min        = GET_VARIABLE( g_variables.m_motion_blur_falling_min, float );
		set.m_falling_max        = GET_VARIABLE( g_variables.m_motion_blur_falling_max, float );
		g_classic.update( camera, set, now, snapshot.m_classic );
	}
	else
		g_classic = { };

	snapshot.m_blend = GET_VARIABLE( g_variables.m_true_motion_blur, bool );
	snapshot.m_cuts  = g_cuts;
	std::memcpy( snapshot.m_eye, origin, sizeof( snapshot.m_eye ) );

	std::lock_guard lock( g_snapshot_lock );
	g_snapshot = snapshot;
}

bool n_motion_blur::run( n_fx::frame_t& frame )
{
	snapshot_t snapshot{ };
	{
		std::lock_guard lock( g_snapshot_lock );
		snapshot = g_snapshot;
	}

	const double now = seconds( );
	bool drawn       = false;
	bool blended     = false;

	if ( snapshot.m_time > 0.0 && now - snapshot.m_time < 0.1 ) {
		/* classic first, frame blend last ( it keeps the finished picture ) */
		if ( snapshot.m_classic[ 0 ] || snapshot.m_classic[ 1 ] || snapshot.m_classic[ 2 ] || snapshot.m_classic[ 3 ] ) {
			float block[ math::k_classic_rows ][ 4 ];
			math::classic_constants( snapshot.m_classic, block );
			drawn |= pass( frame, math::k_classic_shader, block[ 0 ], math::k_classic_rows );
		}

		const bool depth = snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_depth, bool );
		scene_t scene{ };
		if ( ( depth || ( snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) ) ) && n_scene_depth::get( scene.m_depth ) )
			scene.m_ok = frame_view_proj( scene.m_view_proj );

		if ( depth )
			drawn |= streak( frame, snapshot, scene, now );
		else
			g_streak_ok = false;

		if ( snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_debug, int ) == 0 )
			drawn |= blended = blend( frame, snapshot, scene, now );

		if ( scene.m_depth.m_srv )
			scene.m_depth.m_srv->Release( );
	}
	else
		g_streak_ok = false;

	if ( !blended ) {
		g_history_ok  = false;
		g_last_weight = 0.f;
	}

	if ( GET_VARIABLE( g_variables.m_motion_blur_test, bool ) )
		drawn |= pass( frame, math::k_tint_shader, nullptr, 0 );

	return drawn;
}

void n_motion_blur::release( )
{
	g_source.release( );
	g_out.release( );
	for ( n_fx::target_t& history : g_history )
		history.release( );
	g_history_ok = false;
}
