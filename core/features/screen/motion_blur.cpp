#include "fx.h"
#include "motion_blur_math.h"

#include "../../config/variables.h"
#include "../../utils/utils.h"
#include "../../../valve/math/math.h"
#include "../../../valve/interfaces/interfaces.h"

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
		bool m_blend      = false;
		unsigned m_frame  = 0;
		unsigned m_cuts   = 0; /* teleports seen: history must not carry across one */
	};

	std::mutex g_snapshot_lock{ };
	snapshot_t g_snapshot{ };

	/* game thread */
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

	/* viewmodel bones: tracker + log on the game thread, result under g_snapshot_lock */
	math::gun_tracker_t g_gun_tracker{ };
	std::atomic< float > g_vm_fov{ 68.f };
	/* the viewmodel camera's planes ( client: its camera copy gets these two convars ) */
	std::atomic< float > g_vm_near{ 1.f }, g_vm_far{ 100.f };
	unsigned g_view_frame = 0; /* game thread */
	unsigned g_gun_frame  = 0;
	bool g_gun_ok         = false;
	math::gun_out_t g_gun{ };
	struct gun_log_t {
		double m_last = 0.0;
		int m_calls = 0, m_drawn = 0, m_repeats = 0, m_frames = 0;
		float m_moved = 0.f, m_node_gap = 0.f, m_node_turn = 0.f, m_root_gap = 0.f;
	} g_gun_log{ };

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
	bool streak( n_fx::frame_t& frame, const snapshot_t& snapshot, const scene_t& scene, const math::gun_out_t* gun, const double now )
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
		set.m_taps      = GET_VARIABLE( g_variables.m_true_motion_blur_samples, int );
		set.m_debug     = debug;
		set.m_gun_streak = GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) ? GET_VARIABLE( g_variables.m_true_motion_blur_vm_streak, float ) : 0.f;
		set.m_gun_slice  = n_scene_depth::gun_slice( );
		if ( set.m_scale <= 0.f && !gun && !debug )
			return false;

		const n_scene_depth::view_t& depth = scene.m_depth;
		bool drawn = false;
		float block[ math::k_streak_rows ][ 4 ];
		ID3D11PixelShader* const shader = n_fx::pixel_shader( depth.m_samples > 1 ? k_depth_ms : std::string( math::k_depth_shader ) );
		if ( shader && math::depth_constants( view_proj, last, static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ),
		                                      static_cast< float >( depth.m_width ), static_cast< float >( depth.m_height ), set, block ) ) {
			math::gun_constants( GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) ? gun : nullptr,
			                     std::max( GET_VARIABLE( g_variables.m_true_motion_blur_vm_amount, float ), 0.f ), g_vm_near.load( ), g_vm_far.load( ),
			                     static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ), set.m_max_px, block );
			ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
			if ( input && g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) ) {
				n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv },
				            block[ 0 ], math::k_streak_rows );
				frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
				drawn = true;
			}
		}
		return drawn;
	}

	/* fp32 history: 8 / 16 bit lerp rounds back to the old value at high weights = ghost that never fades */
	bool blend( n_fx::frame_t& frame, const snapshot_t& snapshot, const scene_t& scene, const double now )
	{
		/* gun mask needs depth: no depth this frame = plain blend, gun takes the world trail. gun weight unused without GUN */
		float block[ math::k_blend_rows ][ 4 ]{ };
		const bool gun = GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) && scene.m_ok;
		if ( gun ) {
			math::depth_settings_t set{ };
			set.m_gun_slice = n_scene_depth::gun_slice( );
			if ( !math::depth_constants( scene.m_view_proj, scene.m_view_proj, static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ),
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

		const float trail = std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_shutter, float ), 0.f, 100.f ) * 0.001f;
		g_last_weight     = g_history_ok ? math::blend_weight( static_cast< float >( gap ), trail ) : 0.f;

		/* gun never in the history ( csgo too ): whole old guns stacked on the new one = steps. its trail is the bone streak */
		math::blend_constants( g_last_weight, 0.f, GET_VARIABLE( g_variables.m_true_motion_blur_gamma, float ), g_history_ok, block );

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

bool n_motion_blur::wants_bones( )
{
	return GET_VARIABLE( g_variables.m_true_motion_blur, bool ) && GET_VARIABLE( g_variables.m_true_motion_blur_depth, bool ) &&
	       GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) && GET_VARIABLE( g_variables.m_true_motion_blur_vm_amount, float ) > 0.f &&
	       GET_VARIABLE( g_variables.m_true_motion_blur_vm_trail, float ) > 0.f;
}

void n_motion_blur::on_viewmodel_fov( const float fov )
{
	if ( std::isfinite( fov ) && fov > 1.f && fov < 179.f )
		g_vm_fov.store( fov );
}

void n_motion_blur::on_arms( math::gun_sample_t& sample )
{
	sample.m_time = seconds( );
	/* FindVar walks every convar: once */
	static const CConVar* const s_near = Interfaces::pConVar ? Interfaces::pConVar->FindVar( "r_csgo_viewmodel_near_plane" ) : nullptr;
	static const CConVar* const s_far  = Interfaces::pConVar ? Interfaces::pConVar->FindVar( "r_csgo_viewmodel_far_plane" ) : nullptr;
	if ( s_near && s_far && s_near->value.fl > 0.01f && s_far->value.fl > s_near->value.fl * 2.f && s_far->value.fl < 1e6f ) {
		g_vm_near = s_near->value.fl;
		g_vm_far  = s_far->value.fl;
	}
	float tan_x = 0.f, tan_y = 0.f;
	math::fov_tangents( g_vm_fov.load( ), n_fx::g_aspect.load( ), tan_x, tan_y );
	const double shutter = std::clamp( GET_VARIABLE( g_variables.m_true_motion_blur_vm_trail, float ), 0.f, 100.f ) * 0.001;

	math::gun_out_t out{ };
	const bool ok = g_gun_tracker.update( sample, shutter, tan_x, tan_y, out );
	{
		std::lock_guard lock( g_snapshot_lock );
		g_gun_ok    = ok;
		g_gun_frame = g_view_frame;
		g_gun       = out;
	}

	/* proof line: ready = bit per k_gun_bone_names ( 3ff = all ), root gap = root bone to the pose it was built on ( the viewmodel offset, a few u ),
	   repeats = same bone build seen twice ( skipped ), updates vs frames = one sample a frame, widest move while only walking ~0 */
	gun_log_t& log = g_gun_log;
	++log.m_calls;
	log.m_drawn += ok ? 1 : 0;
	log.m_moved = std::max( log.m_moved, out.m_widest );
	if ( sample.m_have_built ) {
		log.m_node_gap  = std::max( log.m_node_gap, std::sqrt( math::dist2( sample.m_node_origin, sample.m_built_origin ) ) );
		log.m_node_turn = std::max( { log.m_node_turn, std::fabs( math::normalize_angle( sample.m_node_angles[ 0 ] - sample.m_built_angles[ 0 ] ) ),
		                              std::fabs( math::normalize_angle( sample.m_node_angles[ 1 ] - sample.m_built_angles[ 1 ] ) ) } );
		if ( sample.m_bones[ 0 ].m_ready )
			log.m_root_gap = std::max( log.m_root_gap, std::sqrt( math::dist2( sample.m_bones[ 0 ].m_pos, sample.m_built_origin ) ) );
	}

	if ( sample.m_time - log.m_last >= 5.0 ) {
		unsigned ready = 0;
		for ( int b = 0; b < math::k_gun_bones; ++b )
			ready |= sample.m_bones[ b ].m_ready ? 1u << b : 0u;
		const float camera_gap  = std::sqrt( math::dist2( sample.m_camera_origin, g_last_camera.m_origin ) );
		const float camera_turn = std::fabs( math::normalize_angle( sample.m_camera_angles[ 1 ] - g_last_camera.m_angles[ 1 ] ) );
		MESSAGE_INFO( "[f_screen] mb gun: %d updates, %d drawn, %d repeats, %d frames | bones ready %x, proxies %d, resets %d | "
		              "post-hook offset max %.2f u %.2f deg, root gap max %.2f u, camera vs view %.2f u %.2f deg | vm fov %.1f near %.2f far %.0f, widest move %.4f uv | set trail %.1f ms amount %.2f streak %.2f strength %.2f",
		              log.m_calls, log.m_drawn, log.m_repeats, log.m_frames, ready, out.m_count, g_gun_tracker.m_resets, log.m_node_gap, log.m_node_turn,
		              log.m_root_gap, camera_gap, camera_turn, g_vm_fov.load( ), g_vm_near.load( ), g_vm_far.load( ), log.m_moved,
		              GET_VARIABLE( g_variables.m_true_motion_blur_vm_trail, float ), GET_VARIABLE( g_variables.m_true_motion_blur_vm_amount, float ),
		              GET_VARIABLE( g_variables.m_true_motion_blur_vm_streak, float ), GET_VARIABLE( g_variables.m_true_motion_blur_camera, float ) );
		const double last = sample.m_time;
		log               = { };
		log.m_last        = last;
	}
}

void n_motion_blur::on_arms_repeat( )
{
	++g_gun_log.m_repeats;
}

bool n_motion_blur::wants_depth( )
{
	return GET_VARIABLE( g_variables.m_true_motion_blur, bool ) &&
	       ( GET_VARIABLE( g_variables.m_true_motion_blur_depth, bool ) || GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) );
}

bool n_motion_blur::wanted( )
{
	return GET_VARIABLE( g_variables.m_true_motion_blur, bool );
}

float n_motion_blur::last_weight( )
{
	return g_last_weight;
}

void n_motion_blur::preload( )
{
	n_fx::prefetch( math::k_blend_shader );
	n_fx::prefetch( math::k_resolve_shader );
	n_fx::prefetch( math::k_depth_shader );
	n_fx::prefetch( k_depth_ms );
	n_fx::prefetch( k_blend_gun );
	n_fx::prefetch( k_blend_gun_ms );
}

void n_motion_blur::on_override_view( const float origin[ 3 ], const float angles[ 3 ] )
{
	const double now = seconds( );

	math::camera_t camera{ };
	std::memcpy( camera.m_origin, origin, sizeof( camera.m_origin ) );
	std::memcpy( camera.m_angles, angles, sizeof( camera.m_angles ) );

	/* second OverrideView of the same frame: m_frame counts frames */
	if ( now - g_last_time < 0.0005 && !std::memcmp( &camera, &g_last_camera, sizeof( camera ) ) )
		return;

	const float step[ 3 ] = { origin[ 0 ] - g_last_camera.m_origin[ 0 ], origin[ 1 ] - g_last_camera.m_origin[ 1 ], origin[ 2 ] - g_last_camera.m_origin[ 2 ] };
	if ( math::dot3( step, step ) > 128.f * 128.f )
		++g_cuts;

	g_last_time   = now;
	g_last_camera = camera;
	++g_gun_log.m_frames;

	snapshot_t snapshot{ };
	snapshot.m_time = now;

	snapshot.m_blend = GET_VARIABLE( g_variables.m_true_motion_blur, bool );
	snapshot.m_cuts  = g_cuts;
	snapshot.m_frame = ++g_view_frame;

	std::lock_guard lock( g_snapshot_lock );
	g_snapshot = snapshot;
}

bool n_motion_blur::run( n_fx::frame_t& frame )
{
	snapshot_t snapshot{ };
	math::gun_out_t gun{ };
	bool gun_fresh = false;
	{
		std::lock_guard lock( g_snapshot_lock );
		snapshot = g_snapshot;
		gun      = g_gun;
		/* hook + OverrideView run once a frame each, either first. no new bones = gun still or hidden */
		gun_fresh = g_gun_ok && g_snapshot.m_frame - g_gun_frame <= 1;
	}

	const double now = seconds( );
	bool drawn       = false;
	bool blended     = false;

	if ( snapshot.m_time > 0.0 && now - snapshot.m_time < 0.1 ) {
		/* frame blend, streak last: streaked gun pixels in the history would come back as steps */
		const bool depth = snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_depth, bool );
		scene_t scene{ };
		if ( ( depth || ( snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_vm, bool ) ) ) && n_scene_depth::get( scene.m_depth ) )
			scene.m_ok = frame_view_proj( scene.m_view_proj );

		if ( snapshot.m_blend && GET_VARIABLE( g_variables.m_true_motion_blur_debug, int ) == 0 )
			drawn |= blended = blend( frame, snapshot, scene, now );

		if ( depth )
			drawn |= streak( frame, snapshot, scene, gun_fresh ? &gun : nullptr, now );
		else
			g_streak_ok = false;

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
