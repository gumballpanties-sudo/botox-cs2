#include "fx.h"
#include "motion_blur_math.h"

#include "../../config/variables.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <chrono>
#include <cstring>

/* world ambient occlusion. engine has 2 kinds, neither takes a color: ssao ( r_ssao*, world ) + ao proxies ( capsule / box blobs under players,
   materials/sheen.cpp hk_ao_generate scales their prim alpha ). color layer = own ao from the scene depth copy at the hud point; while it draws,
   engine ssao is off so the corners take the color instead of a dark under layer. no depth = engine ssao back */
namespace
{
	namespace math = n_motion_blur_math;

	double seconds( )
	{
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	enum e_cvar_type : std::uint32_t { type_bool = 0, type_int32 = 3, type_float = 7 };

	struct cvar_slot_t {
		const char* m_name;
		CConVar* m_convar = nullptr;
		bool m_captured   = false;
		std::uint64_t m_stored = 0;
	};
	cvar_slot_t g_ssao{ "r_ssao" }, g_strength{ "r_ssao_strength" };
	bool g_looked = false;

	std::atomic< float > g_proxy_scale{ 1.f };
	std::atomic< double > g_last_drawn{ 0.0 };

	/* render thread */
	n_fx::target_t g_source{ }, g_out{ };
	const std::string k_shader_ms = std::string( "#define MS 1\n" ) + math::k_ao_shader;
	int g_drawn = 0, g_no_depth = 0, g_no_matrix = 0;
	UINT g_depth_w = 0, g_depth_h = 0, g_depth_samples = 0;
	double g_last_log = 0.0;

	void look_up( cvar_slot_t& slot, const bool any_int )
	{
		CConVar* const convar = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( slot.m_name ) : nullptr;
		const bool ok         = convar && ( any_int ? convar->nType == type_bool || convar->nType == type_int32 : convar->nType == type_float );
		slot.m_convar         = ok ? convar : nullptr;
		MESSAGE_INFO( "[f_world] ao: %s %s ( type %u )", slot.m_name, ok ? "found" : convar ? "WRONG TYPE" : "MISSING", convar ? convar->nType : 0u );
	}

	CVarValue* capture( cvar_slot_t& slot )
	{
		if ( !slot.m_convar )
			return nullptr;
		if ( !slot.m_captured ) {
			std::memcpy( &slot.m_stored, &slot.m_convar->value, sizeof( slot.m_stored ) );
			slot.m_captured = true;
		}
		return &slot.m_convar->value;
	}

	void restore( cvar_slot_t& slot )
	{
		if ( slot.m_captured && slot.m_convar )
			std::memcpy( &slot.m_convar->value, &slot.m_stored, sizeof( slot.m_stored ) );
		slot.m_captured = false;
	}

	void set_switch( cvar_slot_t& slot, const bool on )
	{
		if ( CVarValue* const value = capture( slot ) ) {
			if ( slot.m_convar->nType == type_bool )
				value->i1 = on;
			else
				value->i32 = on ? 1 : 0;
		}
	}
}

bool n_ambient_occlusion::wanted( )
{
	return GET_VARIABLE( g_variables.m_ambient_occlusion, bool ) &&
	       ( GET_VARIABLE( g_variables.m_ambient_occlusion_color, c_color )[ 3 ] > 0 || GET_VARIABLE( g_variables.m_ambient_occlusion_debug, bool ) );
}

float n_ambient_occlusion::proxy_scale( )
{
	return g_proxy_scale.load( std::memory_order_relaxed );
}

/* game thread ( world on_paint ), like dof: values written straight */
void n_ambient_occlusion::update( const bool restore_only )
{
	if ( restore_only || !GET_VARIABLE( g_variables.m_ambient_occlusion, bool ) ) {
		restore( g_ssao );
		restore( g_strength );
		g_proxy_scale = 1.f;
		return;
	}
	if ( !g_looked ) {
		g_looked = true;
		look_up( g_ssao, true );
		look_up( g_strength, false );
	}

	const float strength = std::clamp( GET_VARIABLE( g_variables.m_ambient_occlusion_strength, float ), 0.f, 4.f );
	g_proxy_scale        = strength;

	const bool own_drawing = wanted( ) && seconds( ) - g_last_drawn.load( ) < 0.5;
	set_switch( g_ssao, !own_drawing && strength > 0.f );
	if ( CVarValue* const value = capture( g_strength ) ) {
		float stored = 0.f;
		std::memcpy( &stored, &g_strength.m_stored, sizeof( stored ) );
		value->fl = stored * strength;
	}
}

void n_ambient_occlusion::preload( )
{
	n_fx::prefetch( math::k_ao_shader );
	n_fx::prefetch( k_shader_ms );
}

/* render thread at the hud point, lock held */
bool n_ambient_occlusion::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] )
{
	float matrix[ 4 ][ 4 ];
	if ( view_proj )
		std::memcpy( matrix, view_proj, sizeof( matrix ) );
	else if ( const auto* const live = Math::ViewMatrix( ) )
		std::memcpy( matrix, *live, sizeof( matrix ) );
	else {
		++g_no_matrix;
		return false;
	}

	bool drawn = false;
	n_scene_depth::view_t depth{ };
	if ( !n_scene_depth::get( depth ) )
		++g_no_depth;
	else {
		g_depth_w = depth.m_width, g_depth_h = depth.m_height, g_depth_samples = depth.m_samples;

		const c_color color = GET_VARIABLE( g_variables.m_ambient_occlusion_color, c_color );
		math::ao_settings_t set{ };
		set.m_radius   = GET_VARIABLE( g_variables.m_ambient_occlusion_radius, float );
		set.m_max_px   = 0.08f * static_cast< float >( frame.m_height );
		set.m_strength = std::clamp( GET_VARIABLE( g_variables.m_ambient_occlusion_strength, float ), 0.f, 4.f );
		set.m_debug    = GET_VARIABLE( g_variables.m_ambient_occlusion_debug, bool );
		for ( int i = 0; i < 4; ++i )
			set.m_color[ i ] = color[ i ] / 255.f;

		float block[ math::k_ao_rows ][ 4 ];
		ID3D11PixelShader* const shader = n_fx::pixel_shader( depth.m_samples > 1 ? k_shader_ms : std::string( math::k_ao_shader ) );
		if ( shader && math::ao_constants( matrix, static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ), static_cast< float >( depth.m_width ),
		                                   static_cast< float >( depth.m_height ), set, block ) ) {
			ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
			if ( input && g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) ) {
				n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv }, block[ 0 ],
				            math::k_ao_rows );
				frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
				drawn = true;
			}
		}
		depth.m_srv->Release( );
	}

	if ( drawn ) {
		++g_drawn;
		g_last_drawn = seconds( );
	}
	if ( const double now = seconds( ); now - g_last_log >= 5.0 ) {
		g_last_log = now;
		MESSAGE_INFO( "[f_world] ao: drawn %d, no depth %d, no matrix %d | depth %ux%u x%u | engine ssao %s", g_drawn, g_no_depth, g_no_matrix, g_depth_w, g_depth_h,
		              g_depth_samples, drawn ? "off ( own layer )" : "on" );
		g_drawn = g_no_depth = g_no_matrix = 0;
	}
	return drawn;
}

void n_ambient_occlusion::release( )
{
	g_source.release( );
	g_out.release( );
}
