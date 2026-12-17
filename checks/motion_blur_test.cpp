// built + run by motion_blur_test.bat: production shaders + math on a WARP device
#define NOMINMAX
#include "../core/features/screen/motion_blur_math.h"
#include "../core/features/screen/reflections_math.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>
#include "prelude.h" // k_prelude, k_vertex cut out of fx.cpp by the bat

using Microsoft::WRL::ComPtr;
using namespace n_motion_blur_math;

constexpr int W = 640, H = 360;
struct px { float r, g, b, a; };
using image = std::vector< px >;

void check( bool ok, const char* what )
{
	std::printf( "%s %s\n", ok ? "ok  " : "FAIL", what );
	if ( !ok )
		std::exit( 1 );
}

struct gpu_t {
	ComPtr< ID3D11Device > dev;
	ComPtr< ID3D11DeviceContext > ctx;
	ComPtr< ID3D11VertexShader > vs;
	ComPtr< ID3D11SamplerState > smp[ 2 ];

	ComPtr< ID3DBlob > compile( const std::string& src, const char* profile )
	{
		ComPtr< ID3DBlob > code, err;
		if ( FAILED( D3DCompile( src.data( ), src.size( ), nullptr, nullptr, nullptr, "main", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err ) ) ) {
			std::printf( "%s\n", err ? static_cast< char* >( err->GetBufferPointer( ) ) : "?" );
			std::exit( 1 );
		}
		return code;
	}

	gpu_t( )
	{
		check( SUCCEEDED( D3D11CreateDevice( nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx ) ), "warp device" );
		const auto code = compile( k_vertex, "vs_5_0" );
		dev->CreateVertexShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &vs );
		D3D11_SAMPLER_DESC d{ };
		d.AddressU = d.AddressV = d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		d.MaxLOD   = D3D11_FLOAT32_MAX;
		d.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		dev->CreateSamplerState( &d, &smp[ 0 ] );
		d.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		dev->CreateSamplerState( &d, &smp[ 1 ] );
	}

	image run( const char* body, const image& in, const float* rows, int count, const image* second = nullptr, const std::vector< float >* depth = nullptr, const image* third = nullptr )
	{
		const auto code = compile( std::string( k_prelude ) + body, "ps_5_0" );
		ComPtr< ID3D11PixelShader > ps;
		dev->CreatePixelShader( code->GetBufferPointer( ), code->GetBufferSize( ), nullptr, &ps );

		float block[ 32 ][ 4 ]{ };
		if ( rows )
			std::memcpy( block, rows, sizeof( float ) * 4 * count );
		D3D11_BUFFER_DESC bd{ sizeof( block ), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
		D3D11_SUBRESOURCE_DATA bi{ block };
		ComPtr< ID3D11Buffer > cb;
		dev->CreateBuffer( &bd, &bi, &cb );

		D3D11_TEXTURE2D_DESC td{ W, H, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET };
		D3D11_SUBRESOURCE_DATA ti{ in.data( ), W * sizeof( px ) };
		ComPtr< ID3D11Texture2D > src, src2, src3, dst, read, dep;
		ComPtr< ID3D11ShaderResourceView > srv[ 3 ], dsrv;
		ComPtr< ID3D11RenderTargetView > rtv;
		dev->CreateTexture2D( &td, &ti, &src );
		dev->CreateTexture2D( &td, nullptr, &dst );
		dev->CreateShaderResourceView( src.Get( ), nullptr, &srv[ 0 ] );
		if ( second ) {
			D3D11_SUBRESOURCE_DATA ti2{ second->data( ), W * sizeof( px ) };
			dev->CreateTexture2D( &td, &ti2, &src2 );
			dev->CreateShaderResourceView( src2.Get( ), nullptr, &srv[ 1 ] );
		}
		if ( third ) {
			D3D11_SUBRESOURCE_DATA ti3{ third->data( ), W * sizeof( px ) };
			dev->CreateTexture2D( &td, &ti3, &src3 );
			dev->CreateShaderResourceView( src3.Get( ), nullptr, &srv[ 2 ] );
		}
		dev->CreateRenderTargetView( dst.Get( ), nullptr, &rtv );
		td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		dev->CreateTexture2D( &td, nullptr, &read );

		const D3D11_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
		ctx->RSSetViewports( 1, &vp );
		ctx->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
		ctx->VSSetShader( vs.Get( ), nullptr, 0 );
		ctx->PSSetShader( ps.Get( ), nullptr, 0 );
		ctx->PSSetConstantBuffers( 0, 1, cb.GetAddressOf( ) );
		ctx->PSSetSamplers( 0, 1, smp[ 0 ].GetAddressOf( ) );
		ctx->PSSetSamplers( 1, 1, smp[ 1 ].GetAddressOf( ) );
		if ( depth ) {
			D3D11_TEXTURE2D_DESC dd = td;
			dd.Format    = DXGI_FORMAT_R32_FLOAT;
			dd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			dd.Usage     = D3D11_USAGE_DEFAULT;
			dd.CPUAccessFlags = 0;
			D3D11_SUBRESOURCE_DATA di{ depth->data( ), W * sizeof( float ) };
			check( SUCCEEDED( dev->CreateTexture2D( &dd, &di, &dep ) ), "depth texture" );
			dev->CreateShaderResourceView( dep.Get( ), nullptr, &dsrv );
		}
		ID3D11ShaderResourceView* views[ 9 ] = { srv[ 0 ].Get( ), srv[ 1 ].Get( ), srv[ 2 ].Get( ), nullptr, nullptr, nullptr, nullptr, nullptr, dsrv.Get( ) };
		ctx->PSSetShaderResources( 0, 9, views );
		ctx->OMSetRenderTargets( 1, rtv.GetAddressOf( ), nullptr );
		ctx->Draw( 3, 0 );
		ctx->CopyResource( read.Get( ), dst.Get( ) );

		image out( W * H );
		D3D11_MAPPED_SUBRESOURCE m{ };
		check( SUCCEEDED( ctx->Map( read.Get( ), 0, D3D11_MAP_READ, 0, &m ) ), "readback" );
		for ( int y = 0; y < H; ++y )
			std::memcpy( &out[ y * W ], static_cast< char* >( m.pData ) + y * m.RowPitch, W * sizeof( px ) );
		ctx->Unmap( read.Get( ), 0 );
		return out;
	}
};

image make( const std::function< float( int, int ) >& f )
{
	image out( W * H );
	for ( int y = 0; y < H; ++y )
		for ( int x = 0; x < W; ++x ) {
			const float v    = f( x, y );
			out[ y * W + x ] = { v, v, v, 0.25f };
		}
	return out;
}

/* lit pixels on the line through the centre = smear length */
int smear( const image& img, const bool horizontal )
{
	int n = 0;
	for ( int i = 0; i < ( horizontal ? W : H ); ++i )
		n += img[ horizontal ? H / 2 * W + i : i * W + W / 2 ].r > 0.002f;
	return n;
}

float diff( const image& a, const image& b )
{
	float worst = 0.f;
	for ( size_t i = 0; i < a.size( ); ++i )
		worst = std::max( { worst, std::fabs( a[ i ].r - b[ i ].r ), std::fabs( a[ i ].a - b[ i ].a ) } );
	return worst;
}

int main( )
{
	gpu_t gpu;
	const image vline = make( []( int x, int ) { return std::abs( x - W / 2 ) <= 1 ? 1.f : 0.f; } );
	const image hline = make( []( int, int y ) { return std::abs( y - H / 2 ) <= 1 ? 1.f : 0.f; } );

	const auto play = [ & ]( const image& in, float yaw_speed, float fps, const float start_yaw = 10.f ) {
		classic_t c{ };
		float v[ 4 ]{ };
		camera_t cam{ };
		for ( int i = 0; i < 60; ++i ) {
			cam.m_angles[ 1 ] = normalize_angle( start_yaw + yaw_speed * i / fps );
			c.update( cam, { }, 100.0 + i / double( fps ), v );
		}
		float b[ k_classic_rows ][ 4 ];
		classic_constants( v, b );
		return gpu.run( k_classic_shader, in, b[ 0 ], k_classic_rows );
	};

	check( diff( play( vline, 0, 200 ), vline ) < 1e-5f, "classic: camera still = picture untouched" );
	check( smear( play( vline, 300, 200 ), true ) > 8, "classic: yaw smears" );
	check( smear( play( vline, 300, 200, 179.9f - 300.f * 59 / 200 ), true ) > 8, "classic: +-180 yaw wrap" );
	check( play( vline, 300, 200 )[ 1000 ].a == 0.25f, "classic: alpha kept" );

	/* frame blend: blend pass -> float history, resolve pass -> screen */
	const auto frame = [ & ]( const image& now, const image& history, float weight, float gamma, image& next ) {
		float c[ k_blend_rows ][ 4 ]{ };
		blend_constants( weight, weight, gamma, weight > 0.f, c );
		next = gpu.run( k_blend_shader, now, c[ 0 ], k_blend_rows, &history );
		return gpu.run( k_resolve_shader, now, c[ 0 ], k_blend_rows, &next );
	};
	const image black = make( []( int, int ) { return 0.f; } );
	const image white = make( []( int, int ) { return 1.f; } );
	image nan_history = white;
	for ( px& p : nan_history )
		p.r = p.g = p.b = std::nanf( "" );
	image next;

	check( diff( frame( vline, nan_history, 0.f, 2.2f, next ), vline ) < 1e-4f, "blend: weight 0 = picture untouched, junk history ignored" );
	const image half = frame( black, white, 0.5f, 1.f, next );
	check( std::fabs( half[ 7 ].r - 0.5f ) < 1e-5f && half[ 7 ].a == 0.25f, "blend: weight .5 gamma 1 = average, alpha from frame now" );
	check( frame( black, white, 0.5f, 2.2f, next )[ 7 ].r > 0.7f, "blend: gamma 2.2 = brights win" );

	/* moving bar ( forward walk / bob = any change on screen ) leaves a trail behind it */
	image history = black, shown;
	const float w144 = blend_weight( 1.f / 144.f, 0.008f );
	for ( int i = 0; i < 10; ++i ) {
		const image bar = make( [ i ]( int x, int ) { return std::abs( x - ( 100 + i * 20 ) ) <= 2 ? 1.f : 0.f; } );
		shown = frame( bar, history, i ? w144 : 0.f, 1.f, next );
		history = next;
	}
	const float at_now = shown[ H / 2 * W + 280 ].r, one_back = shown[ H / 2 * W + 260 ].r, far_back = shown[ H / 2 * W + 100 ].r;
	std::printf( "     trail: now %.3f, 1 frame back %.3f, 9 frames back %.4f\n", at_now, one_back, far_back );
	check( one_back > 0.2f && one_back < at_now && far_back < one_back, "blend: moving bar trails and fades" );

	/* still picture: history settles on it exactly ( no ghost stuck in the float buffer ) */
	for ( int i = 0; i < 400; ++i ) {
		shown   = frame( black, history, blend_weight( 1.f / 300.f, 0.1f ), 1.f, next );
		history = next;
	}
	check( shown[ H / 2 * W + 280 ].r < 1.f / 512.f, "blend: old frames fade out fully" );

	/* trail length in seconds is the same at 144 and 360 fps */
	const float left144 = std::pow( blend_weight( 1.f / 144.f, 0.02f ), 144.f * 0.05f ), left360 = std::pow( blend_weight( 1.f / 360.f, 0.02f ), 360.f * 0.05f );
	std::printf( "     left after 50 ms: 144 fps %.4f, 360 fps %.4f\n", left144, left360 );
	check( std::fabs( left144 - left360 ) < 1e-4f, "blend: fps independent" );
	check( blend_weight( 0.f, 0.01f ) == 0.f && blend_weight( 0.01f, 0.f ) == 0.f && blend_weight( 1.f, 1000.f ) <= 0.98f, "blend: weight edges" );

	/* streak history: 400 fps, shutter 1 / 120 s = motion from 4 frames back ( 10 ms ), not 1 */
	{
		static vp_history_t hist{ };
		const float id[ 4 ][ 4 ]{ };
		check( hist.pick( 1.0, 1.0 / 120.0 ) == -1, "vp history: empty = none" );
		for ( int i = 0; i < 100; ++i )
			hist.push( i * 0.0025, id );
		const double now = 100 * 0.0025;
		const int p      = hist.pick( now, 1.0 / 120.0 );
		check( p >= 0 && std::fabs( ( now - hist.m_time[ p ] ) - 0.01 ) < 1e-9, "vp history: newest frame one shutter back" );
		check( std::fabs( ( now - hist.m_time[ hist.pick( now, 0.0 ) ] ) - 0.0025 ) < 1e-9, "vp history: shutter 0 = last frame" );
		check( std::fabs( ( now - hist.m_time[ hist.pick( now, 1.0 ) ] ) - 64 * 0.0025 ) < 1e-9, "vp history: too short = oldest kept" );
		hist.clear( );
		check( hist.pick( now, 0.0 ) == -1, "vp history: clear" );
	}

	/* ---- depth streak: camera at origin looking +x. wall at x = 500 below ndc y 0.3, sky above, gun patch at 20 units ---- */
	{
		float probe[ 4 ][ 4 ] = { { 2, 0, 0, 1 }, { 0, 3, 1, 0 }, { 0, 0, 1, 4 }, { 1, 0, 0, 1 } }, inv[ 4 ][ 4 ];
		check( invert4( probe, inv ), "invert4: invertible" );
		gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + k_depth_shader, "ps_5_0" );
		check( true, "depth shader msaa variant compiles" );
		float worst = 0.f;
		for ( int r = 0; r < 4; ++r )
			for ( int c = 0; c < 4; ++c ) {
				float v = 0.f;
				for ( int k = 0; k < 4; ++k )
					v += probe[ r ][ k ] * inv[ k ][ c ];
				worst = std::max( worst, std::fabs( v - ( r == c ? 1.f : 0.f ) ) );
			}
		check( worst < 1e-5f, "invert4: m x inverse = identity" );

		const float tan_x = 16.f / 9.f * 0.75f, tan_y = 0.75f; /* fov 90 */
		const float fx = 1.f / tan_x, fy = 1.f / tan_y;
		struct z_t { float a, b, sky; const char* name; };
		const z_t reversed{ 0.f, 4.f, 0.f, "reversed z" }, standard{ 100000.f / ( 100000.f - 4.f ), -4.f * 100000.f / ( 100000.f - 4.f ), 1.f, "standard z" };

		/* clip = ( fx x, fy y, a z + b, z ) in view space, d = a + b / z */
		const auto view_proj = [ & ]( const float eye[ 3 ], const float angles[ 3 ], const z_t& z, float m[ 4 ][ 4 ] ) {
			float basis[ 3 ][ 3 ];
			view_basis( angles, basis );
			const float scale[ 3 ] = { fx, fy, 1.f };
			for ( int r = 0; r < 2; ++r ) {
				for ( int c = 0; c < 3; ++c )
					m[ r ][ c ] = basis[ r ][ c ] * scale[ r ];
				m[ r ][ 3 ] = -dot3( basis[ r ], eye ) * scale[ r ];
			}
			for ( int c = 0; c < 3; ++c ) {
				m[ 2 ][ c ] = basis[ 2 ][ c ] * z.a;
				m[ 3 ][ c ] = basis[ 2 ][ c ];
			}
			m[ 2 ][ 3 ] = -dot3( basis[ 2 ], eye ) * z.a + z.b;
			m[ 3 ][ 3 ] = -dot3( basis[ 2 ], eye );
		};
		const auto is_gun = [ ]( int x, int y ) { return x > W * 6 / 10 && x < W * 9 / 10 && y > H * 7 / 10 && y < H * 95 / 100; };
		const auto is_sky = [ ]( int, int y ) { return 1.f - ( y + 0.5f ) / H * 2.f > 0.3f; };
		const auto scene_depth = [ & ]( const z_t& z ) {
			std::vector< float > d( W * H );
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					d[ y * W + x ] = is_gun( x, y ) ? z.a + z.b / 20.f : is_sky( x, y ) ? z.sky : z.a + z.b / 500.f;
			return d;
		};
		const image stripes = make( [ & ]( int x, int y ) { return is_gun( x, y ) ? 0.5f : ( x / 4 ) % 2 ? 1.f : 0.f; } );

		const float zero[ 3 ]{ };
		const auto streak = [ & ]( const z_t& z, const float eye_last[ 3 ], const float angles_last[ 3 ], int debug ) {
			float now[ 4 ][ 4 ], last[ 4 ][ 4 ], b[ k_depth_rows ][ 4 ];
			view_proj( zero, zero, z, now );
			view_proj( eye_last, angles_last, z, last );
			depth_settings_t set{ };
			set.m_scale  = 4.f;
			set.m_max_px = 60.f;
			set.m_debug  = debug;
			check( depth_constants( now, last, zero, W, H, W, H, set, b ), "depth constants" );
			const std::vector< float > d = scene_depth( z );
			return gpu.run( k_depth_shader, stripes, b[ 0 ], k_depth_rows, nullptr, &d );
		};
		const auto at = [ ]( const image& img, float u, float v ) { return img[ static_cast< int >( v * H ) * W + static_cast< int >( u * W ) ]; };

		const float back10[ 3 ] = { -10.f, 0.f, 0.f };
		for ( const z_t* z : { &reversed, &standard } ) {
			std::printf( "     -- %s\n", z->name );
			check( diff( streak( *z, zero, zero, 0 ), stripes ) == 0.f, "depth: camera still = picture untouched" );

			/* moved 10 forward: wall point at ndc x 0.8 was at 0.8 x 500 / 510. px = ndc delta x W / 2, x scale 4 */
			const image motion = streak( *z, back10, zero, 2 );
			const float expect = 0.8f * ( 1.f - 500.f / 510.f ) * W * 0.5f * 4.f;
			const float got    = at( motion, 0.9f, 0.8f ).r * 60.f;
			std::printf( "     forward: edge streak expect %.2f px, got %.2f, centre %.3f\n", expect, got, at( motion, 0.5f, 0.5f ).r * 60.f );
			check( std::fabs( got - expect ) < 0.5f, "depth: forward walk = radial streak, right length" );
			check( at( motion, 0.5f, 0.5f ).r * 60.f < 0.2f, "depth: forward walk = centre still" );
			std::printf( "     sky motion %.3f %.3f px\n", at( motion, 0.1f, 0.2f ).r * 60.f, at( motion, 0.1f, 0.2f ).g * 60.f );
			check( at( motion, 0.1f, 0.2f ).r * 60.f < 0.5f && at( motion, 0.1f, 0.2f ).g * 60.f < 0.5f, "depth: forward walk = sky under the blur threshold" );
			check( at( motion, 0.75f, 0.8f ).b == 1.f && at( motion, 0.75f, 0.8f ).r == 0.f, "depth: gun flagged, no motion" );

			const image walked = streak( *z, back10, zero, 0 );
			check( std::fabs( at( walked, 0.5f, 0.5f ).r - at( stripes, 0.5f, 0.5f ).r ) < 1e-4f, "depth: forward walk leaves centre sharp" );
			check( std::fabs( at( walked, 0.05f, 0.8f ).r - at( stripes, 0.05f, 0.8f ).r ) > 0.1f, "depth: forward walk smears the edge" );
			float gun_err = 0.f;
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					if ( is_gun( x, y ) )
						gun_err = std::max( gun_err, std::fabs( walked[ y * W + x ].r - stripes[ y * W + x ].r ) );
			check( gun_err == 0.f, "depth: gun stays sharp" );

			const float turned[ 3 ] = { 0.f, -3.f, 0.f };
			const image turn = streak( *z, zero, turned, 0 );
			check( std::fabs( at( turn, 0.1f, 0.2f ).r - at( stripes, 0.1f, 0.2f ).r ) > 0.1f, "depth: turn smears the sky" );
			check( turn[ 1000 ].a == 0.25f, "depth: alpha kept" );

			const image view = streak( *z, zero, zero, 1 );
			check( at( view, 0.75f, 0.8f ).r == 1.f && at( view, 0.75f, 0.8f ).g < 0.3f, "depth view: gun red" );
			check( at( view, 0.3f, 0.8f ).r > at( view, 0.3f, 0.2f ).r, "depth view: wall brighter than sky" );

			/* viewmodel streak: off = gun sharp on a turn, on = gun gets the turn smear, not the walk */
			const float gun_u = 0.75f, gun_v = 0.8f;
			const auto gun_motion = [ & ]( const float eye_last[ 3 ], const float angles_last[ 3 ], float gun_streak ) {
				float now[ 4 ][ 4 ], last[ 4 ][ 4 ], b[ k_depth_rows ][ 4 ];
				view_proj( zero, zero, *z, now );
				view_proj( eye_last, angles_last, *z, last );
				depth_settings_t set{ };
				set.m_scale      = 4.f;
				set.m_max_px     = 60.f;
				set.m_debug      = 2;
				set.m_gun_streak = gun_streak;
				depth_constants( now, last, zero, W, H, W, H, set, b );
				const std::vector< float > d = scene_depth( *z );
				return at( gpu.run( k_depth_shader, stripes, b[ 0 ], k_depth_rows, nullptr, &d ), gun_u, gun_v ).r * 60.f;
			};
			/* small turn: no clamp. yaw x motion depends on screen x only, so wall right above the gun = same smear */
			const float nudge[ 3 ] = { 0.f, -0.5f, 0.f };
			const float turn_off = gun_motion( zero, nudge, 0.f ), turn_on = gun_motion( zero, nudge, 1.f ), walk_on = gun_motion( back10, zero, 1.f );
			const float wall_turn = at( streak( *z, zero, nudge, 2 ), gun_u, 0.6f ).r * 60.f;
			std::printf( "     gun turn: off %.2f px, on %.2f px ( wall above %.2f ), walk on %.3f px\n", turn_off, turn_on, wall_turn, walk_on );
			check( turn_off == 0.f, "vm streak off: gun still on a turn" );
			check( turn_on > 5.f && std::fabs( turn_on - wall_turn ) < 0.05f * wall_turn, "vm streak 1: gun turn smear = world turn smear" );
			check( walk_on < 0.01f, "vm streak: walking does not smear the gun" );

			/* gun aware blend: gun pixels + their old spots take the gun weight, world the world weight */
			const std::string gun_blend = std::string( "#define GUN 1\n" ) + k_blend_shader;
			const auto blend_gun = [ & ]( float world_w, float gun_w, const image& history_in ) {
				float now[ 4 ][ 4 ], b[ k_blend_rows ][ 4 ]{ };
				view_proj( zero, zero, *z, now );
				depth_settings_t set{ };
				depth_constants( now, now, zero, W, H, W, H, set, b );
				blend_constants( world_w, gun_w, 1.f, true, b );
				const std::vector< float > d = scene_depth( *z );
				return gpu.run( gun_blend.c_str( ), black, b[ 0 ], k_blend_rows, &history_in, &d );
			};
			image hist = white;
			for ( int y = 0; y < H; ++y )
				for ( int x = 0; x < W; ++x )
					hist[ y * W + x ].a = x < W / 10 ? 1.f : 0.f; /* left strip: gun was here last frame */
			const image vm_sharp = blend_gun( 0.5f, 0.f, hist );
			std::printf( "     gun blend ( world .5, gun 0 ): world %.3f, gun %.3f, old gun spot %.3f\n", at( vm_sharp, 0.3f, 0.8f ).r, at( vm_sharp, gun_u, gun_v ).r,
			             at( vm_sharp, 0.05f, 0.8f ).r );
			check( std::fabs( at( vm_sharp, 0.3f, 0.8f ).r - 0.5f ) < 1e-4f, "gun blend: world takes world weight" );
			check( at( vm_sharp, gun_u, gun_v ).r == 0.f && at( vm_sharp, gun_u, gun_v ).a == 1.f, "gun blend: gun 0 = sharp, flagged in history" );
			check( at( vm_sharp, 0.05f, 0.8f ).r == 0.f && at( vm_sharp, 0.05f, 0.8f ).a == 0.f, "gun blend: no gun ghost left where it was" );
			const image vm_trail = blend_gun( 0.f, 0.5f, hist );
			check( at( vm_trail, 0.3f, 0.8f ).r == 0.f, "gun blend: world 0 = world sharp" );
			check( std::fabs( at( vm_trail, gun_u, gun_v ).r - 0.5f ) < 1e-4f && std::fabs( at( vm_trail, 0.05f, 0.8f ).r - 0.5f ) < 1e-4f,
			       "gun blend: gun trail on gun + its old spot" );
			gpu.compile( std::string( k_prelude ) + "#define GUN 1\n#define MS 1\n" + k_blend_shader, "ps_5_0" );
			gpu.compile( std::string( k_prelude ) + k_blend_shader, "ps_5_0" );

			/* ---- colored ao: floor z -64 meets wall x 300 ( up to z 150, sky above ), gun patch at 20 units ---- */
			{
				float eye[ 3 ], moved[ 4 ][ 4 ];
				const float spot[ 3 ] = { 12.f, -40.f, 70.f }, look[ 3 ] = { 20.f, 33.f, 0.f };
				view_proj( spot, look, *z, moved );
				check( eye_from_view_proj( moved, eye ) && std::fabs( eye[ 0 ] - 12.f ) + std::fabs( eye[ 1 ] + 40.f ) + std::fabs( eye[ 2 ] - 70.f ) < 1e-2f,
				       "ao: eye from view proj" );

				float vp[ 4 ][ 4 ], inv[ 4 ][ 4 ];
				view_proj( zero, zero, *z, vp );
				invert4( vp, inv );
				const auto clip = [ & ]( const float p[ 3 ], float out[ 4 ] ) {
					for ( int r = 0; r < 4; ++r )
						out[ r ] = vp[ r ][ 0 ] * p[ 0 ] + vp[ r ][ 1 ] * p[ 1 ] + vp[ r ][ 2 ] * p[ 2 ] + vp[ r ][ 3 ];
				};
				std::vector< float > d( W * H );
				for ( int y = 0; y < H; ++y )
					for ( int x = 0; x < W; ++x ) {
						if ( is_gun( x, y ) ) {
							d[ y * W + x ] = z->a + z->b / 20.f;
							continue;
						}
						const float n[ 4 ] = { ( x + 0.5f ) / W * 2.f - 1.f, 1.f - ( y + 0.5f ) / H * 2.f, z->a + z->b / 100.f, 1.f };
						float w[ 4 ]{ };
						for ( int r = 0; r < 4; ++r )
							w[ r ] = inv[ r ][ 0 ] * n[ 0 ] + inv[ r ][ 1 ] * n[ 1 ] + inv[ r ][ 2 ] * n[ 2 ] + inv[ r ][ 3 ] * n[ 3 ];
						const float dir[ 3 ] = { w[ 0 ] / w[ 3 ], w[ 1 ] / w[ 3 ], w[ 2 ] / w[ 3 ] };
						float t = 1e30f;
						if ( dir[ 2 ] < 0.f )
							t = -64.f / dir[ 2 ];
						if ( dir[ 0 ] > 0.f && 300.f / dir[ 0 ] < t && 300.f / dir[ 0 ] * dir[ 2 ] < 150.f )
							t = 300.f / dir[ 0 ];
						const float hit[ 3 ] = { dir[ 0 ] * t, dir[ 1 ] * t, dir[ 2 ] * t };
						float c[ 4 ];
						clip( hit, c );
						d[ y * W + x ] = t < 1e29f && c[ 3 ] < 90000.f ? c[ 2 ] / c[ 3 ] : z->sky;
					}
				const auto uv_of = [ & ]( const float p[ 3 ], float& u, float& v ) {
					float c[ 4 ];
					clip( p, c );
					u = c[ 0 ] / c[ 3 ] * 0.5f + 0.5f;
					v = 0.5f - c[ 1 ] / c[ 3 ] * 0.5f;
				};
				const image grey = make( []( int, int ) { return 0.5f; } );
				const auto ao = [ & ]( bool debug, const float color[ 4 ] ) {
					ao_settings_t set{ };
					set.m_debug = debug;
					std::memcpy( set.m_color, color, sizeof( set.m_color ) );
					float b[ k_ao_rows ][ 4 ];
					check( ao_constants( vp, W, H, W, H, set, b ), "ao constants" );
					return gpu.run( k_ao_shader, grey, b[ 0 ], k_ao_rows, nullptr, &d );
				};
				const float black4[ 4 ] = { 0.f, 0.f, 0.f, 1.f }, red4[ 4 ] = { 1.f, 0.f, 0.f, 1.f };
				const image occ = ao( true, black4 );
				const float p_corner[ 3 ] = { 300.f, 0.f, -60.f }, p_floor[ 3 ] = { 120.f, 0.f, -64.f }, p_wall[ 3 ] = { 300.f, 0.f, 60.f }, p_sky[ 3 ] = { 1000.f, 0.f, 700.f };
				float u, v;
				uv_of( p_corner, u, v );
				const float o_corner = 1.f - at( occ, u, v ).r;
				uv_of( p_floor, u, v );
				const float o_floor = 1.f - at( occ, u, v ).r;
				uv_of( p_wall, u, v );
				const float o_wall = 1.f - at( occ, u, v ).r;
				const float p_base[ 3 ] = { 296.f, 0.f, -64.f }, p_base12[ 3 ] = { 288.f, 0.f, -64.f };
				uv_of( p_base, u, v );
				const float o_base = 1.f - at( occ, u, v ).r;
				uv_of( p_base12, u, v );
				const float o_base12 = 1.f - at( occ, u, v ).r;
				std::printf( "     ao: wall 4 above floor %.3f, floor 4 before wall %.3f, 12 before %.3f, open floor %.3f, open wall %.3f\n", o_corner, o_base, o_base12, o_floor,
				             o_wall );
				check( o_base > 0.3f && o_corner > 0.1f && o_base > o_base12, "ao: floor / wall corner occluded, fades out from it" );
				check( o_floor < 0.05f && o_wall < 0.05f, "ao: open floor + wall clean" );

				const image tinted = ao( false, red4 );
				uv_of( p_base, u, v );
				check( at( tinted, u, v ).r > at( tinted, u, v ).g + 0.1f && tinted[ 1000 ].a == 0.25f, "ao: color goes into the corner, alpha kept" );
				uv_of( p_sky, u, v );
				check( at( tinted, u, v ).r == 0.5f && at( tinted, u, v ).g == 0.5f, "ao: sky untouched" );
				check( at( tinted, gun_u, gun_v ).r == 0.5f && at( tinted, gun_u, gun_v ).g == 0.5f, "ao: gun untouched" );

				/* ---- reflections, same scene: wall carries its height in red + green 1, floor + gun dark, sky blue ---- */
				{
					namespace ssr = n_reflections_math;
					image scene( W * H );
					for ( int y = 0; y < H; ++y )
						for ( int x = 0; x < W; ++x ) {
							const float n[ 4 ] = { ( x + 0.5f ) / W * 2.f - 1.f, 1.f - ( y + 0.5f ) / H * 2.f, d[ y * W + x ], 1.f };
							float w[ 4 ]{ };
							for ( int r = 0; r < 4; ++r )
								w[ r ] = inv[ r ][ 0 ] * n[ 0 ] + inv[ r ][ 1 ] * n[ 1 ] + inv[ r ][ 2 ] * n[ 2 ] + inv[ r ][ 3 ] * n[ 3 ];
							px& c = scene[ y * W + x ];
							if ( is_gun( x, y ) )
								c = { 0.f, 0.f, 0.f, 0.25f };
							else if ( d[ y * W + x ] == z->sky )
								c = { 0.f, 0.f, 1.f, 0.25f };
							else if ( w[ 2 ] / w[ 3 ] > -63.9f )
								c = { ( w[ 2 ] / w[ 3 ] + 64.f ) / 214.f, 1.f, 0.f, 0.25f };
							else
								c = { 0.f, 0.f, 0.f, 0.25f };
						}
					for ( int quality = 0; quality < 3; ++quality ) {
						ssr::settings_t set{ };
						set.m_intensity = 1.f, set.m_falloff = 0.f, set.m_quality = quality;
						float b[ ssr::k_rows ][ 4 ];
						check( ssr::constants( vp, W, H, W, H, set, b ), "reflections: constants" );
						image normals = gpu.run( ssr::k_normals_shader, scene, b[ 0 ], ssr::k_rows, nullptr, &d );
						uv_of( p_floor, u, v );
						check( at( normals, u, v ).b > 0.99f, "reflections: floor normal up" );
						ssr::axis( b, true );
						normals = gpu.run( ssr::k_smooth_shader, normals, b[ 0 ], ssr::k_rows );
						ssr::axis( b, false );
						normals = gpu.run( ssr::k_smooth_shader, normals, b[ 0 ], ssr::k_rows );
						const image sky = gpu.run( ssr::k_sky_shader, scene, b[ 0 ], ssr::k_rows, nullptr, &d );
						check( sky[ 0 ].b > 0.99f && sky[ 0 ].g < 0.01f && sky[ 0 ].a > 0.9f, "reflections: sky color = sky pixels only" );
						image r = gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &scene, &d, &sky );
						const image raw = r;
						r = gpu.run( ssr::k_blur_shader, r, b[ 0 ], ssr::k_rows, &normals );
						ssr::axis( b, true );
						r = gpu.run( ssr::k_blur_shader, r, b[ 0 ], ssr::k_rows, &normals );
						const image done = gpu.run( ssr::k_composite_shader, r, b[ 0 ], ssr::k_rows, &scene );

						/* floor at x reflects the wall at -64 + ( 300 - x ) * 64 / x */
						float worst = 0.f;
						int holes   = 0;
						for ( float x = 110.f; x <= 290.f; x += 2.f )
							for ( float y = -60.f; y <= 60.f; y += 4.f ) {
								const float p[ 3 ] = { x, y, -64.f };
								uv_of( p, u, v );
								if ( u < 0.02f || u > 0.98f || v > 0.98f || is_gun( static_cast< int >( u * W ), static_cast< int >( v * H ) ) )
									continue;
								const px c = at( raw, u, v );
								if ( c.g < 0.5f * c.a || c.a < 0.3f ) {
									++holes;
									continue;
								}
								worst = std::max( worst, std::fabs( c.r / c.a * 214.f - ( 300.f - x ) * 64.f / x ) );
							}
						std::printf( "     reflections q%d: mirrored wall height off by max %.1f units, %d holes\n", quality, worst, holes );
						check( worst < 6.f && holes == 0, "reflections: floor mirrors the right part of the wall, no holes" );

						/* no smear: next to the screen border only faded reflections or the plain sky color, never edge pixels of the wall */
						float smear_g = 0.f;
						for ( int y = H / 2; y < H; ++y )
							for ( const int x : { 1, W - 2 } )
								smear_g = std::max( smear_g, scene[ y * W + x ].g > 0.f ? 0.f : raw[ y * W + x ].g );
						std::printf( "     reflections q%d: wall color left at the border %.3f\n", quality, smear_g );
						check( smear_g < 0.35f, "reflections: border does not smear" );

						const float p_mid[ 3 ] = { 200.f, 0.f, -64.f };
						uv_of( p_mid, u, v );
						check( at( done, u, v ).g > 0.5f && at( done, u, v ).a == 0.25f, "reflections: end up on the floor, alpha kept" );
						uv_of( p_sky, u, v );
						check( at( done, u, v ).b == 1.f && at( done, u, v ).r == 0.f, "reflections: sky untouched" );
						check( at( done, gun_u, gun_v ).g == 0.f && at( done, gun_u, gun_v ).b == 0.f, "reflections: gun untouched" );

						/* cs2: world drawn into 0 .. 0.95 of the buffer. folded = same picture, unfolded = bent */
						if ( z->sky == 1.f ) {
							std::vector< float > slice = d;
							for ( float& value : slice )
								value = value == z->sky ? 1.f : value * 0.95f;
							const auto mirror_error = [ & ]( const bool fold ) {
								float m[ 4 ][ 4 ], s[ ssr::k_rows ][ 4 ];
								std::memcpy( m, vp, sizeof( m ) );
								if ( fold )
									fold_depth_range( m, 0.f, 0.95f );
								ssr::constants( m, W, H, W, H, set, s );
								const image nn = gpu.run( ssr::k_normals_shader, scene, s[ 0 ], ssr::k_rows, nullptr, &slice );
								const image rr = gpu.run( ssr::k_trace_shader, nn, s[ 0 ], ssr::k_rows, &scene, &slice, &sky );
								float off = 0.f;
								for ( float x = 110.f; x <= 290.f; x += 4.f ) {
									const float p[ 3 ] = { x, 0.f, -64.f };
									uv_of( p, u, v );
									const px c = at( rr, u, v );
									off = std::max( off, c.a > 0.f ? std::fabs( c.r / c.a * 214.f - ( 300.f - x ) * 64.f / x ) : 99.f );
								}
								return off;
							};
							const float good = mirror_error( true ), bent = mirror_error( false );
							std::printf( "     reflections q%d: depth slice 0.95, off by %.1f folded, %.1f unfolded\n", quality, good, bent );
							check( good < 6.f && bent > 15.f, "reflections: depth slice undone" );
						}

						set.m_intensity = 0.f;
						ssr::constants( vp, W, H, W, H, set, b );
						const image none = gpu.run( ssr::k_composite_shader, gpu.run( ssr::k_trace_shader, normals, b[ 0 ], ssr::k_rows, &scene, &d, &sky ), b[ 0 ], ssr::k_rows, &scene );
						check( diff( none, scene ) < 1e-6f, "reflections: intensity 0 = picture untouched" );
					}
				}
			}
		}
	}
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + k_ao_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_normals_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_trace_shader, "ps_5_0" );
	gpu.compile( std::string( k_prelude ) + "#define MS 1\n" + n_reflections_math::k_sky_shader, "ps_5_0" );
	check( true, "ao + reflections msaa variants compile" );

	const image red = gpu.run( k_tint_shader, vline, nullptr, 0 );
	check( red[ H / 2 * W + W / 2 ].r == 1.f && red[ H / 2 * W + W / 2 ].g < 0.4f, "tint" );
	std::puts( "ALL OK" );
}
