#include "fx.h"
#include "ambient_occlusion_math.h"

#include "../../config/variables.h"
#include "../materials/materials.h"
#include "../../../valve/functions/entity_system.h"
#include "../../../valve/interfaces/interfaces.h"
#include "../../../valve/math/math.h"

#include <chrono>
#include <cstring>

/* botox csgo ambient occlusion at the hud point, from the scene depth copy. while it draws, the engine's own ssao is off ( else corners darken twice ) */
namespace
{
	namespace math = n_ambient_occlusion_math;

	double seconds( )
	{
		return std::chrono::duration< double >( std::chrono::steady_clock::now( ).time_since_epoch( ) ).count( );
	}

	/* ---- game thread: r_ssao switch ---- */
	enum e_cvar_type : std::uint32_t { type_bool = 0, type_int32 = 3 };

	CConVar* g_ssao         = nullptr;
	bool g_looked           = false;
	bool g_captured         = false;
	std::uint64_t g_stored  = 0;

	void engine_ssao( const bool off )
	{
		if ( !g_looked && off ) {
			g_looked = true;
			g_ssao   = Interfaces::pConVar ? Interfaces::pConVar->GetConVar( "r_ssao" ) : nullptr;
			MESSAGE_INFO( "[f_world] ao: r_ssao %s ( type %u )", g_ssao ? "found" : "MISSING", g_ssao ? g_ssao->nType : 0u );
			if ( g_ssao && g_ssao->nType != type_bool && g_ssao->nType != type_int32 )
				g_ssao = nullptr;
		}
		if ( !g_ssao || off == g_captured )
			return;
		if ( !off )
			std::memcpy( &g_ssao->value, &g_stored, sizeof( g_stored ) );
		else {
			std::memcpy( &g_stored, &g_ssao->value, sizeof( g_stored ) );
			if ( g_ssao->nType == type_bool )
				g_ssao->value.i1 = false;
			else
				g_ssao->value.i32 = 0;
		}
		g_captured = off;
	}

	/* ---- game thread: fog + smokes the picture has over the world, depth knows neither ---- */
	std::mutex g_scene_lock{ };
	math::scene_t g_scene{ };

	int g_fog_index = 0, g_smoke_index[ math::k_smokes ]{ }, g_smoke_count = 0;

	template< class T >
	bool read( C_BaseEntity* entity, const std::uint32_t offset, T& out )
	{
		__try {
			std::memcpy( &out, reinterpret_cast< const std::uint8_t* >( entity ) + offset, sizeof( T ) );
			return offset != 0;
		} __except ( EXCEPTION_EXECUTE_HANDLER ) {
			return false;
		}
	}

	C_BaseEntity* entity_of_class( const int index, const char* name )
	{
		C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
		const char* const found    = entity ? n_materials::class_name( entity ) : nullptr;
		return found && !std::strcmp( found, name ) ? entity : nullptr;
	}

	constexpr const char* k_fog_class   = "C_GradientFog";
	constexpr const char* k_smoke_class = "C_SmokeGrenadeProjectile";

	/* one 512 entity chunk per frame, networked entities end at 16384. the list swaps in when the round is done */
	void scan( )
	{
		static const std::uint32_t enabled_at = SchemaManager::GetOffset( k_fog_class, "m_bIsEnabled" );
		static int s_chunk = 0, s_fog = 0, s_count = 0, s_smokes[ math::k_smokes ]{ };
		for ( int index = s_chunk * 512; index < ( s_chunk + 1 ) * 512; ++index ) {
			C_BaseEntity* const entity = EntitySystem::GetEntityByIndex( index );
			const char* const name     = entity ? n_materials::class_name( entity ) : nullptr;
			bool enabled               = false;
			if ( !name )
				continue;
			if ( s_count < math::k_smokes && !std::strcmp( name, k_smoke_class ) )
				s_smokes[ s_count++ ] = index;
			else if ( !s_fog && !std::strcmp( name, k_fog_class ) && read( entity, enabled_at, enabled ) && enabled )
				s_fog = index;
		}
		if ( ++s_chunk < 32 )
			return;
		g_fog_index   = s_fog;
		g_smoke_count = s_count;
		std::memcpy( g_smoke_index, s_smokes, sizeof( g_smoke_index ) );
		s_chunk = s_fog = s_count = 0;
	}

	void read_fog( math::scene_t& out )
	{
		/* our own fogs sit on top of the map's */
		if ( GET_VARIABLE( g_variables.m_volumetric_fog, bool ) ) {
			out.m_fog_end      = GET_VARIABLE( g_variables.m_volumetric_fog_distance, float );
			out.m_fog_opacity  = GET_VARIABLE( g_variables.m_volumetric_fog_density, float );
			out.m_fog_exponent = 0.5f + GET_VARIABLE( g_variables.m_volumetric_fog_anisotropy, float ) * 8.f;
			return;
		}
		if ( GET_VARIABLE( g_variables.m_fog, bool ) ) {
			out.m_fog_start   = GET_VARIABLE( g_variables.m_fog_start, float );
			out.m_fog_end     = std::max( GET_VARIABLE( g_variables.m_fog_end, float ), out.m_fog_start + 1.f );
			out.m_fog_opacity = GET_VARIABLE( g_variables.m_fog_density, float ) * 0.01f;
			return;
		}

		static const std::uint32_t start_at = SchemaManager::GetOffset( k_fog_class, "m_flFogStartDistance" ), end_at = SchemaManager::GetOffset( k_fog_class, "m_flFogEndDistance" ),
		                           opacity_at = SchemaManager::GetOffset( k_fog_class, "m_flFogMaxOpacity" ), exponent_at = SchemaManager::GetOffset( k_fog_class, "m_flFogFalloffExponent" );
		C_BaseEntity* const fog = g_fog_index ? entity_of_class( g_fog_index, k_fog_class ) : nullptr;
		float v[ 4 ]{ };
		if ( !fog || !read( fog, start_at, v[ 0 ] ) || !read( fog, end_at, v[ 1 ] ) || !read( fog, opacity_at, v[ 2 ] ) || !read( fog, exponent_at, v[ 3 ] ) )
			return;
		for ( const float value : v )
			if ( !std::isfinite( value ) )
				return;
		out.m_fog_start = v[ 0 ], out.m_fog_end = v[ 1 ], out.m_fog_opacity = v[ 2 ], out.m_fog_exponent = v[ 3 ];
	}

	/* ponytail: csgo's sphere, not cs2's real smoke voxels. a smoke squeezed by walls is off at its rim, read the voxels if that shows */
	void read_smokes( math::scene_t& out )
	{
		static const std::uint32_t did_at = SchemaManager::GetOffset( k_smoke_class, "m_bDidSmokeEffect" ), begin_at = SchemaManager::GetOffset( k_smoke_class, "m_nSmokeEffectTickBegin" ),
		                           position_at = SchemaManager::GetOffset( k_smoke_class, "m_vSmokeDetonationPos" );
		constexpr float k_life = 20.5f; /* cs2 smoke: thins from ~17 s on */
		const CGlobalVars* const globals = Interfaces::GlobalVars( );
		for ( int i = 0; globals && i < g_smoke_count; ++i ) {
			C_BaseEntity* const smoke = entity_of_class( g_smoke_index[ i ], k_smoke_class );
			bool did                  = false;
			int begin                 = 0;
			float at[ 3 ]{ };
			if ( !smoke || !read( smoke, did_at, did ) || !did || !read( smoke, begin_at, begin ) || begin <= 0 || !read( smoke, position_at, at ) )
				continue;
			const float elapsed = static_cast< float >( globals->TickCount - begin ) / 64.f;
			const float radius  = 140.f * std::clamp( elapsed, 0.f, 1.f ) * std::clamp( ( k_life - elapsed ) / 3.5f, 0.f, 1.f );
			if ( radius <= 0.f || !std::isfinite( at[ 0 ] + at[ 1 ] + at[ 2 ] ) )
				continue;
			float* const slot = out.m_smoke[ out.m_smoke_count++ ];
			slot[ 0 ] = at[ 0 ], slot[ 1 ] = at[ 1 ], slot[ 2 ] = at[ 2 ] + 68.f, slot[ 3 ] = radius;
		}
	}

	std::atomic< double > g_last_drawn{ 0.0 };

	/* ---- render thread ---- */
	n_fx::target_t g_normals{ }, g_half{ }, g_occlusion{ };

	/* the ones that read depth have an msaa twin */
	const std::string k_normals[ 2 ]   = { n_reflections_math::k_normals_shader, std::string( "#define MS 1\n" ) + n_reflections_math::k_normals_shader };
	const std::string k_half[ 2 ]      = { math::k_half_shader, std::string( "#define MS 1\n" ) + math::k_half_shader };
	const std::string k_occlusion[ 2 ] = { math::k_occlusion_shader, std::string( "#define MS 1\n" ) + math::k_occlusion_shader };
	const std::string k_composite[ 2 ] = { math::k_composite_shader, std::string( "#define MS 1\n" ) + math::k_composite_shader };

	int g_drawn = 0, g_no_depth = 0, g_compiling = 0, g_failed = 0;
	double g_last_log = 0.0;

	bool draw_passes( n_fx::frame_t& frame, const float matrix[ 4 ][ 4 ], const n_scene_depth::view_t& depth, const math::scene_t& scene )
	{
		const int ms                       = depth.m_samples > 1 ? 1 : 0;
		ID3D11PixelShader* const normals   = n_fx::pixel_shader( k_normals[ ms ] );
		ID3D11PixelShader* const occlusion = n_fx::pixel_shader( k_occlusion[ ms ] );
		ID3D11PixelShader* const composite = n_fx::pixel_shader( k_composite[ ms ] );
		ID3D11PixelShader* const half      = n_fx::pixel_shader( k_half[ ms ] );
		if ( !normals || !half || !occlusion || !composite ) {
			++g_compiling;
			return false;
		}

		math::settings_t set{ };
		set.m_radius     = GET_VARIABLE( g_variables.m_ambient_occlusion_radius, float );
		set.m_intensity  = GET_VARIABLE( g_variables.m_ambient_occlusion_intensity, float );
		set.m_bias       = GET_VARIABLE( g_variables.m_ambient_occlusion_bias, float );
		set.m_blur       = GET_VARIABLE( g_variables.m_ambient_occlusion_blur, float );
		set.m_fade_start = GET_VARIABLE( g_variables.m_ambient_occlusion_fade_start, float );
		set.m_fade_end   = GET_VARIABLE( g_variables.m_ambient_occlusion_fade_end, float );
		set.m_samples    = GET_VARIABLE( g_variables.m_ambient_occlusion_samples, int );
		set.m_debug      = GET_VARIABLE( g_variables.m_ambient_occlusion_debug, bool );
		if ( !GET_VARIABLE( g_variables.m_ambient_occlusion_viewmodel, bool ) )
			set.m_gun_range = 0.f;
		const c_color color = GET_VARIABLE( g_variables.m_ambient_occlusion_color, c_color );
		for ( int i = 0; i < 4; ++i )
			set.m_color[ i ] = color[ i ] / 255.f;

		const UINT w = frame.m_width, h = frame.m_height;
		const float scale = std::clamp( GET_VARIABLE( g_variables.m_ambient_occlusion_scale, float ), 0.25f, 1.f );
		const UINT ow = std::max( static_cast< UINT >( w * scale ), 16u ), oh = std::max( static_cast< UINT >( h * scale ), 16u );

		float block[ math::k_rows ][ 4 ];
		if ( !math::constants( matrix, static_cast< float >( w ), static_cast< float >( h ), static_cast< float >( ow ), static_cast< float >( oh ),
		                       static_cast< float >( depth.m_width ), static_cast< float >( depth.m_height ), set, scene, block ) ||
		     !g_normals.ensure( frame.m_device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT ) ||
		     !g_half.ensure( frame.m_device, ( depth.m_width + 1 ) / 2, ( depth.m_height + 1 ) / 2, DXGI_FORMAT_R16_FLOAT ) ||
		     !g_occlusion.ensure( frame.m_device, ow, oh, DXGI_FORMAT_R16_FLOAT ) ) {
			++g_failed;
			return false;
		}

		/* blend on the raw bytes: the game's own view can be srgb. made per frame, a kept one would pin the game's texture over a resize */
		D3D11_TEXTURE2D_DESC desc{ };
		frame.m_back->GetDesc( &desc );
		ID3D11RenderTargetView* raw = nullptr;
		if ( desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || desc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ) {
			D3D11_RENDER_TARGET_VIEW_DESC view{ };
			view.Format        = desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
			view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
			frame.m_device->CreateRenderTargetView( frame.m_back, &view, &raw );
		}

		const auto pass = [ & ]( ID3D11PixelShader* shader, const n_fx::target_t& target, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b ) {
			n_fx::draw( shader, target.m_rtv, target.m_width, target.m_height, { a, b, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv }, block[ 0 ], math::k_rows );
		};
		pass( normals, g_normals, nullptr, nullptr );
		pass( half, g_half, nullptr, nullptr );
		pass( occlusion, g_occlusion, g_normals.m_srv, g_half.m_srv );
		n_fx::draw( composite, raw ? raw : frame.m_rtv, w, h, { g_occlusion.m_srv, g_normals.m_srv, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, depth.m_srv }, block[ 0 ],
		            math::k_rows, n_fx::e_blend::alpha );
		if ( raw )
			raw->Release( );
		return true;
	}
}

bool n_ambient_occlusion::wanted( )
{
	return GET_VARIABLE( g_variables.m_ambient_occlusion, bool ) &&
	       ( GET_VARIABLE( g_variables.m_ambient_occlusion_color, c_color )[ 3 ] > 0 || GET_VARIABLE( g_variables.m_ambient_occlusion_debug, bool ) );
}

/* game thread ( world on_paint ) */
void n_ambient_occlusion::update( const bool restore_only )
{
	const bool on = !restore_only && wanted( );
	engine_ssao( on && seconds( ) - g_last_drawn.load( ) < 0.5 );

	math::scene_t scene{ };
	if ( on && EntitySystem::pEntitySystem && Interfaces::pEngineClient && Interfaces::pEngineClient->IsInGame( ) ) {
		const bool fog = GET_VARIABLE( g_variables.m_ambient_occlusion_fog_fade, bool ), smoke = GET_VARIABLE( g_variables.m_ambient_occlusion_smoke_fade, bool );
		if ( fog || smoke )
			scan( );
		if ( fog )
			read_fog( scene );
		if ( smoke )
			read_smokes( scene );
	}
	std::lock_guard lock( g_scene_lock );
	g_scene = scene;
}

void n_ambient_occlusion::preload( )
{
	for ( const std::string& shader : { k_normals[ 0 ], k_half[ 0 ], k_occlusion[ 0 ], k_composite[ 0 ] } )
		n_fx::prefetch( shader );
}

/* render thread at the hud point, lock held */
bool n_ambient_occlusion::run( n_fx::frame_t& frame, const float ( *view_proj )[ 4 ] )
{
	float matrix[ 4 ][ 4 ];
	if ( view_proj )
		std::memcpy( matrix, view_proj, sizeof( matrix ) );
	else if ( const auto* const live = Math::ViewMatrix( ) )
		std::memcpy( matrix, *live, sizeof( matrix ) );
	else
		return false;

	math::scene_t scene{ };
	{
		std::lock_guard lock( g_scene_lock );
		scene = g_scene;
	}

	bool drawn = false;
	n_scene_depth::view_t depth{ };
	if ( !n_scene_depth::get( depth ) )
		++g_no_depth;
	else {
		drawn = draw_passes( frame, matrix, depth, scene );
		depth.m_srv->Release( );
	}
	if ( drawn ) {
		++g_drawn;
		g_last_drawn = seconds( );
	}

	if ( const double now = seconds( ); now - g_last_log >= 5.0 ) {
		g_last_log = now;
		MESSAGE_INFO( "[f_world] ao: drawn %d, no depth %d, shaders not ready %d, failed %d | %ux%u, occlusion %ux%u | fog %.0f .. %.0f opacity %.2f exponent %.2f, smokes %d", g_drawn,
		              g_no_depth, g_compiling, g_failed, frame.m_width, frame.m_height, g_occlusion.m_width, g_occlusion.m_height, scene.m_fog_start, scene.m_fog_end,
		              scene.m_fog_opacity, scene.m_fog_exponent, scene.m_smoke_count );
		g_drawn = g_no_depth = g_compiling = g_failed = 0;
	}
	return drawn;
}

void n_ambient_occlusion::release( )
{
	for ( n_fx::target_t* const target : { &g_normals, &g_half, &g_occlusion } )
		target->release( );
}
