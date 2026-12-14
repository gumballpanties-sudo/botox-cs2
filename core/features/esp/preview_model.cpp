#include "preview_model.h"
#include "preview_anim_data.h"
#include "preview_model_data.h"
#include "../materials/materials.h"
#include "../screen/fx.h"
#include "../../config/variables.h"
#include "../../utils/utils.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

namespace n_oldhuds
{
	bool decode_image( const std::vector< std::uint8_t >& file, int& w, int& h, std::vector< std::uint8_t >& bgra );
}

namespace
{
	namespace data = n_preview_model_data;
	namespace anim = n_preview_anim_data;
	static_assert( anim::k_joints == n_preview_model::k_joints );
	static_assert( data::k_joint_count == n_preview_model::k_joints );
	static_assert( data::k_vertex_stride == 44 );

	std::atomic< bool > g_released{ false };

	/* game's random clip selector, fixed: idle between every fidget */
	constexpr int k_sequence[] = { 0, 1, 0, 2, 0, 3 };
	constexpr float k_fade     = 0.25f;

	n_preview_pose::bone_t frame_bone( const int frame, const int joint )
	{
		const auto* const v = reinterpret_cast< const std::int16_t* >( anim::k_frames ) + ( static_cast< std::size_t >( frame ) * anim::k_joints + joint ) * 7;
		n_preview_pose::bone_t b;
		for ( int i = 0; i < 3; ++i )
			b.pos[ i ] = v[ i ] * anim::k_pos_scale;
		for ( int i = 0; i < 4; ++i )
			b.rot[ i ] = v[ 3 + i ] / 32767.f;
		return b;
	}

	n_preview_pose::bone_t blend( const n_preview_pose::bone_t& a, n_preview_pose::bone_t b, const float f )
	{
		const float dot = a.rot[ 0 ] * b.rot[ 0 ] + a.rot[ 1 ] * b.rot[ 1 ] + a.rot[ 2 ] * b.rot[ 2 ] + a.rot[ 3 ] * b.rot[ 3 ];
		if ( dot < 0.f )
			for ( float& c : b.rot )
				c = -c;
		n_preview_pose::bone_t out;
		for ( int i = 0; i < 3; ++i )
			out.pos[ i ] = a.pos[ i ] + ( b.pos[ i ] - a.pos[ i ] ) * f;
		float len = 0.f;
		for ( int i = 0; i < 4; ++i ) {
			out.rot[ i ] = a.rot[ i ] + ( b.rot[ i ] - a.rot[ i ] ) * f;
			len += out.rot[ i ] * out.rot[ i ];
		}
		len = len > 0.f ? 1.f / std::sqrt( len ) : 1.f;
		for ( float& c : out.rot )
			c *= len;
		return out;
	}

	/* one clip at t seconds ( clamped ), frames lerped */
	void clip_pose( const int clip, const float t, n_preview_model::pose_t& out )
	{
		const anim::clip_t& c = anim::k_clips[ clip ];
		const float at        = std::clamp( t, 0.f, c.duration ) * anim::k_fps;
		const int f0          = ( std::min )( static_cast< int >( at ), c.frame_count - 1 );
		const int f1          = ( std::min )( f0 + 1, c.frame_count - 1 );
		const float f         = at - static_cast< float >( f0 );
		for ( int j = 0; j < n_preview_model::k_joints; ++j )
			out.bones[ j ] = blend( frame_bone( c.first_frame + f0, j ), frame_bone( c.first_frame + f1, j ), f );
	}

	/* pixel math = the game's own shaders ( csgo_effects / csgo_complex / csgo_character / generic ps, decompiled 12-13 ), map light swapped
	   for a fixed studio. linear light, the target is an srgb view */
	constexpr const char* k_shader = R"(
struct ps_in { float4 pos : SV_POSITION; float3 world : TEXCOORD1; float3 nrm : NORMAL; float4 tan : TANGENT; float2 uv : TEXCOORD0; };

#ifdef STAGE_VS
cbuffer camera : register( b0 ) { row_major float4x4 g_view_proj; };
cbuffer bones : register( b1 ) { float4 g_bones[ 258 ]; };
struct vs_in { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; uint4 joints : BLENDINDICES; float4 weights : BLENDWEIGHT; float4 tan : TANGENT; };

float3x4 bone( uint j ) { return float3x4( g_bones[ j * 3 ], g_bones[ j * 3 + 1 ], g_bones[ j * 3 + 2 ] ); }

ps_in vs_main( vs_in v )
{
    float3x4 m = bone( v.joints.x ) * v.weights.x + bone( v.joints.y ) * v.weights.y + bone( v.joints.z ) * v.weights.z + bone( v.joints.w ) * v.weights.w;
    ps_in o;
    o.world = mul( m, float4( v.pos, 1.0 ) );
    o.nrm   = mul( ( float3x3 )m, v.nrm );
    o.tan   = float4( mul( ( float3x3 )m, v.tan.xyz ), v.tan.w );
    o.pos   = mul( g_view_proj, float4( o.world, 1.0 ) );
    o.uv    = v.uv;
    return o;
}
#else
cbuffer look : register( b0 ) {
    float4 g_tint;       // material tint * layer colour ( linear ), alpha = layer alpha * opacity
    float4 g_mode;       // 0 textured 1 complex 2 character 3 generic 4 effects 5 unlit | 0 opaque 1 alpha 2 additive | metal | time
    float4 g_fresnel;    // exponent, falloff, min, max
    float4 g_irid;       // colour boost, iridescent strength, fresnel strength, hue shift
    float4 g_illum;      // self illum rgb ( linear, scaled ), albedo factor
    float4 g_scroll;     // self illum scroll, uv scroll
    float4 g_scale;      // uv scale, mask1 scale
    float4 g_mask_a;     // mask1 pan, mask2 scale
    float4 g_mask_b;     // mask2 pan, mask3 scale
    float4 g_mask_c;     // mask3 pan, cloth on, sheen scale
    float4 g_eye;
};
Texture2D t_color : register( t0 );
Texture2D t_normal : register( t1 );
Texture2D t_orm : register( t2 );
Texture2D t_mask1 : register( t3 ); // effects mask 1, self illum mask, iridescent thickness
Texture2D t_mask2 : register( t4 );
Texture2D t_mask3 : register( t5 );
SamplerState s_color : register( s0 );

float3 to_linear( float3 c ) { return c * ( c * ( c * 0.305306011 + 0.682171111 ) + 0.012522878 ); }

/* studio instead of the map cubemap: floor, horizon, sky + two softboxes, wider with roughness */
float3 env( float3 d, float rough )
{
    float  w   = 0.05 + rough;
    float3 sky = lerp( float3( 0.03, 0.028, 0.027 ), float3( 0.20, 0.22, 0.26 ), smoothstep( -w, w, d.z ) );
    float  key = smoothstep( 0.86 - 0.8 * rough, 0.95, dot( d, normalize( float3( 0.62, 0.50, 0.60 ) ) ) );
    float  rim = smoothstep( 0.80 - 0.8 * rough, 0.95, dot( d, normalize( float3( -0.35, -0.85, 0.40 ) ) ) );
    return sky + ( float3( 3.0, 2.8, 2.5 ) * key + float3( 0.9, 1.1, 1.4 ) * rim ) * ( 1.0 - 0.85 * rough );
}

void add_light( float3 l, float3 color, float3 n, float3 v, float3 f0, float rough, inout float3 diffuse, inout float3 specular )
{
    float  ndl = max( 0.0, dot( n, l ) );
    float3 h   = normalize( l + v );
    float  ndh = dot( h, n ), ldh = max( 0.05, dot( l, h ) );
    float  a2  = rough * rough * rough * rough;
    float  d   = ndh * ndh * ( a2 - 1.0 ) + 1.0;
    specular += f0 * ( a2 / ( d * d * ldh * ldh * ( rough * 4.0 + 2.0 ) ) ) * ndl * color;
    diffuse += ndl * color;
}

float3 hue( float h, float s )
{
    float3 k = saturate( abs( frac( h + float3( 0.0, 2.0 / 3.0, 1.0 / 3.0 ) ) * 6.0 - 3.0 ) - 1.0 );
    return 1.0 - s * ( 1.0 - k );
}

float4 ps_main( ps_in i, bool front : SV_IsFrontFace ) : SV_Target
{
    float  time = g_mode.w;
    float2 uv   = i.uv * g_scale.xy + frac( g_scroll.zw * time );
    float3 ng   = normalize( i.nrm ) * ( front ? 1.0 : -1.0 );
    float3 v    = normalize( g_eye.xyz - i.world );
    float4 tex  = t_color.Sample( s_color, uv );
    float3 albedo = to_linear( tex.rgb ) * g_tint.rgb;
    float  alpha  = g_mode.y > 0.5 ? g_tint.a : 1.0;
    float3 col;

    if ( g_mode.x > 4.5 )
        col = albedo;
    else if ( g_mode.x > 3.5 ) {
        col = albedo * g_irid.x;
        float mask = t_mask1.Sample( s_color, uv * g_scale.zw + g_mask_a.xy * time ).x * t_mask2.Sample( s_color, uv * g_mask_a.zw + g_mask_b.xy * time ).x *
                     t_mask3.Sample( s_color, uv * g_mask_b.zw + g_mask_c.xy * time ).x;
        alpha = saturate( g_tint.a * tex.a * mask * lerp( g_fresnel.z, g_fresnel.w, saturate( pow( saturate( dot( v, ng ) ), g_fresnel.x ) * g_fresnel.y ) ) );
    } else {
        float3 n = ng, f0 = 0.04;
        float rough = 1.0, metal = g_mode.z, ao = 1.0, sheen = 0.0;
        float3 t = normalize( i.tan.xyz ), b = cross( ng, t ) * ( i.tan.w > 0.0 ? 1.0 : -1.0 );
        if ( g_mode.x < 0.5 ) {
            float3 m = t_normal.Sample( s_color, uv ).xyz * 2.0 - 1.0;
            float3 orm = t_orm.Sample( s_color, uv ).xyz;
            m.z = sqrt( saturate( 1.0 - dot( m.xy, m.xy ) ) );
            n = normalize( t * m.x + b * m.y + ng * m.z );
            ao = orm.x;
            rough = orm.y;
            metal = orm.z;
        } else if ( g_mode.x < 2.5 ) {
            /* game normal map: hemi-octahedral rg, roughness b */
            float4 raw = t_normal.Sample( s_color, uv );
            float2 m = float2( raw.x + raw.y - 1.00392163, raw.x - raw.y );
            float3 o = normalize( float3( m, 1.0 - abs( m.x ) - abs( m.y ) ) );
            n = normalize( t * o.x - b * o.y + ng * o.z );
            rough = raw.z;
            if ( g_mode.x > 1.5 ) {
                float4 packed = t_orm.Sample( s_color, uv );
                metal = packed.y;
                sheen = g_mask_c.z * packed.z * ( 1.0 - metal );
            }
        }
        /* geometric roughness, same curve as the game: no sparkle on sharp edges */
        float3 dx = ddx( ng ), dy = ddy( ng );
        rough = clamp( max( rough, pow( saturate( max( dot( dx, dx ), dot( dy, dy ) ) ), 0.333 ) ), 0.06, 1.0 );
        f0 = lerp( f0, saturate( sqrt( albedo ) * g_mask_c.w ), sheen );
        f0 = lerp( f0, albedo, metal );
        if ( g_mode.x > 1.5 && g_mode.x < 2.5 && g_irid.y != 0.0 ) {
            float2 film = t_mask1.Sample( s_color, uv ).xy;
            f0 *= hue( saturate( 1.0 - dot( v, n ) ) * g_irid.z + film.x + g_irid.w, g_irid.y * film.y );
        }

        float3 ambient = lerp( float3( 0.09, 0.085, 0.08 ), float3( 0.24, 0.26, 0.30 ), n.z * 0.5 + 0.5 );
        float3 diffuse = 0.0, specular = 0.0;
        add_light( normalize( float3( 0.62, 0.50, 0.60 ) ), float3( 0.95, 0.88, 0.80 ), n, v, f0, rough, diffuse, specular );
        add_light( normalize( float3( 0.45, -0.85, 0.15 ) ), float3( 0.16, 0.19, 0.24 ), n, v, f0, rough, diffuse, specular );
        add_light( normalize( float3( -0.75, -0.50, 0.45 ) ), float3( 0.45, 0.53, 0.65 ), n, v, f0, rough, diffuse, specular );

        float4 k = float4( -1.0, -0.0275, -0.572, 0.022 ) * rough + float4( 1.0, 0.0425, 1.04, -0.04 );
        float2 ab = float2( -1.04, 1.04 ) * ( min( k.x * k.x, exp2( -9.28 * saturate( dot( v, n ) ) ) ) * k.x + k.y ) + k.zw;
        specular += ( f0 * ab.x + ab.y ) * env( reflect( -v, n ), rough ) * ( g_mode.x > 2.5 ? 0.0 : 1.0 );
        if ( g_mode.x > 2.5 )
            specular = 0.0;
        else if ( g_mode.x < 0.5 )
            specular *= 0.3;
        col = albedo * ( 1.0 - metal ) * ( diffuse + ambient * ao ) + specular * ao;

        if ( g_mode.x > 0.5 && g_mode.x < 1.5 ) {
            float3 glow = to_linear( t_mask1.Sample( s_color, uv + frac( g_scroll.xy * time ) ).rgb ) * g_illum.rgb;
            col += lerp( glow, glow * albedo, g_illum.w );
        }
    }
    /* hdr until after the opacity, like the game's blend: a boosted red rim stays red while it fades */
    col = saturate( max( col, 0.0 ) * alpha );
    /* additive adds no cover in game; the card needs some so glow / inner glow still find the body */
    if ( g_mode.y > 1.5 )
        return float4( col, pow( max( col.r, max( col.g, col.b ) ), 0.4545 ) );
    return float4( col, alpha );
}
#endif
)";

	/* one draw's material, read out of the kv3 text chams.cpp gives the game */
	struct look_t {
		enum e_kind : int { textured = 0, complex, character, generic, effects, unlit };
		int m_kind       = textured;
		bool m_alpha     = false;
		bool m_additive  = false;
		bool m_backfaces = false;
		bool m_wire      = false;
		float m_tint[ 4 ]{ 1.f, 1.f, 1.f, 1.f }; // linear rgb, opacity
		float m_rows[ 8 ][ 4 ]{ { 1.f, 1.f, 0.f, 1.f }, { 1.f }, { }, { }, { 1.f, 1.f, 1.f, 1.f }, { 0.f, 0.f, 1.f, 1.f }, { 0.f, 0.f, 1.f, 1.f }, { } }; // g_fresnel ..
		float m_metal = 0.f;
		int m_slots[ 6 ]{ -1, -1, -1, -1, -1, -1 }; // pattern per texture slot, -1 = solid white
		bool m_parsed = false;
	};

	float to_linear( const float c ) { return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f ); }

	const char* kv_value( const std::string& kv, const char* key )
	{
		const std::size_t at = kv.find( std::string( key ) + " = " );
		return at == std::string::npos ? nullptr : kv.c_str( ) + at + std::strlen( key ) + 3;
	}

	/* "key = 1.0" / "key = [1.0, 2.0]", missing = out untouched */
	void kv_floats( const std::string& kv, const char* key, float* out, const int n )
	{
		const char* p = kv_value( kv, key );
		for ( int i = 0; p && i < n; ++i ) {
			p += std::strspn( p, "[, " );
			char* end     = nullptr;
			const float v = std::strtof( p, &end );
			if ( end == p )
				return;
			out[ i ] = v;
			p        = end;
		}
	}

	bool kv_flag( const std::string& kv, const char* key )
	{
		float v = 0.f;
		kv_floats( kv, key, &v, 1 );
		return v != 0.f;
	}

	/* pattern index, -1 = plain white ( or a texture we do not carry ) */
	int kv_pattern( const std::string& kv, const char* key )
	{
		const char* const p = kv_value( kv, key );
		for ( int i = 0; p && i < static_cast< int >( std::size( data::k_patterns ) ); ++i )
			if ( std::strncmp( p + std::strlen( "resource:\"" ), data::k_patterns[ i ].path, std::strlen( data::k_patterns[ i ].path ) ) == 0 )
				return i;
		return -1;
	}

	look_t parse_look( const std::string& kv )
	{
		look_t out;
		out.m_parsed         = true;
		const auto is_shader = [ & ]( const char* name ) { return kv.find( std::string( "shader = \"" ) + name ) != std::string::npos; };
		out.m_wire           = is_shader( "tools_wireframe" );
		out.m_kind           = is_shader( "csgo_complex" ) ? look_t::complex : is_shader( "csgo_character" ) ? look_t::character : is_shader( "generic" ) ? look_t::generic :
		                                                                                         is_shader( "csgo_effects" ) ? look_t::effects : look_t::unlit;
		out.m_additive       = kv_flag( kv, "F_ADDITIVE_BLEND" );
		out.m_alpha          = !out.m_additive && ( out.m_kind == look_t::effects || kv_flag( kv, "F_TRANSLUCENT" ) );
		out.m_backfaces      = out.m_wire || kv_flag( kv, "F_RENDER_BACKFACES" );

		kv_floats( kv, "g_vColorTint", out.m_tint, 3 );
		/* solidcolor + generic take the tint raw ( bloom = 8 ), the csgo_ shaders convert it */
		for ( int i = 0; i < 3 && kv.find( "shader = \"csgo_" ) != std::string::npos; ++i )
			out.m_tint[ i ] = to_linear( out.m_tint[ i ] );
		kv_floats( kv, "g_flOpacityScale", &out.m_tint[ 3 ], 1 );
		kv_floats( kv, "g_flMetalness", &out.m_metal, 1 );

		auto& r = out.m_rows;
		kv_floats( kv, "g_flFresnelExponent", &r[ 0 ][ 0 ], 1 );
		kv_floats( kv, "g_flFresnelFalloff", &r[ 0 ][ 1 ], 1 );
		kv_floats( kv, "g_flFresnelMin", &r[ 0 ][ 2 ], 1 );
		kv_floats( kv, "g_flFresnelMax", &r[ 0 ][ 3 ], 1 );
		kv_floats( kv, "g_flColorBoost", &r[ 1 ][ 0 ], 1 );
		if ( kv_flag( kv, "F_IRIDESCENCE" ) )
			kv_floats( kv, "g_flIridescentStrength", &r[ 1 ][ 1 ], 1 );
		kv_floats( kv, "g_flIridescentFresnelStrength", &r[ 1 ][ 2 ], 1 );
		kv_floats( kv, "g_flIridescentHueShift", &r[ 1 ][ 3 ], 1 );
		const bool illum = kv_flag( kv, "F_SELF_ILLUM" );
		if ( illum ) {
			/* g_vSelfIllumTintScaled = 2 ^ brightness * scale * tint */
			float brightness = 0.f, scale = 1.f, tint[ 3 ]{ 1.f, 1.f, 1.f };
			kv_floats( kv, "g_flSelfIllumBrightness", &brightness, 1 );
			kv_floats( kv, "g_flSelfIllumScale", &scale, 1 );
			kv_floats( kv, "g_vSelfIllumTint", tint, 3 );
			for ( int i = 0; i < 3; ++i )
				r[ 2 ][ i ] = std::exp2( brightness ) * scale * to_linear( tint[ i ] );
			kv_floats( kv, "g_flSelfIllumAlbedoFactor", &r[ 2 ][ 3 ], 1 );
		}
		kv_floats( kv, "g_vSelfIllumScrollSpeed", &r[ 3 ][ 0 ], 2 );
		kv_floats( kv, "g_vTexCoordScrollSpeed", &r[ 3 ][ 2 ], 2 );
		kv_floats( kv, "g_vTexCoordScale", &r[ 4 ][ 0 ], 2 );
		kv_floats( kv, "g_vMask1Scale", &r[ 4 ][ 2 ], 2 );
		kv_floats( kv, "g_vMask1PanSpeed", &r[ 5 ][ 0 ], 2 );
		kv_floats( kv, "g_vMask2Scale", &r[ 5 ][ 2 ], 2 );
		kv_floats( kv, "g_vMask2PanSpeed", &r[ 6 ][ 0 ], 2 );
		kv_floats( kv, "g_vMask3Scale", &r[ 6 ][ 2 ], 2 );
		kv_floats( kv, "g_vMask3PanSpeed", &r[ 7 ][ 0 ], 2 );
		r[ 7 ][ 2 ] = kv_flag( kv, "F_CLOTH_SHADING" ) ? 1.f : 0.f;
		r[ 7 ][ 3 ] = 1.f;
		kv_floats( kv, "g_flSheenScale", &r[ 7 ][ 3 ], 1 );

		out.m_slots[ 0 ] = kv_pattern( kv, "g_tColor" );
		out.m_slots[ 1 ] = kv_pattern( kv, "g_tNormal" );
		out.m_slots[ 2 ] = kv_pattern( kv, "g_tMetalness" );
		out.m_slots[ 3 ] = kv_pattern( kv, illum ? "g_tSelfIllumMask" : out.m_kind == look_t::character ? "g_tIridescentThickness_Mask" : "g_tMask1" );
		out.m_slots[ 4 ] = kv_pattern( kv, "g_tMask2" );
		out.m_slots[ 5 ] = kv_pattern( kv, "g_tMask3" );
		/* self illum masks are the only atlas textures: the exported cell stands for the whole sheet */
		if ( illum && out.m_slots[ 3 ] >= 0 ) {
			const float tile = data::k_patterns[ out.m_slots[ 3 ] ].tile;
			for ( float* const uv : { &r[ 4 ][ 0 ], &r[ 4 ][ 1 ], &r[ 3 ][ 0 ], &r[ 3 ][ 1 ], &r[ 3 ][ 2 ], &r[ 3 ][ 3 ] } )
				*uv *= tile;
		}
		return out;
	}

	/* render thread. style = layer style - 1 ( chams.cpp e_chams_mat_style ), opaque = layer alpha 255: same variant pick as the game side */
	const look_t& chams_look( const int style, const bool occluded, const bool opaque )
	{
		static look_t s_looks[ 64 ][ 3 ];
		look_t& look = s_looks[ std::clamp( style, 0, 63 ) ][ occluded ? 2 : opaque ? 0 : 1 ];
		if ( !look.m_parsed )
			look = parse_look( n_materials::chams_preview_material( style, occluded, opaque ) );
		return look;
	}

	constexpr int k_look_rows = 11; // cbuffer look
	static_assert( sizeof( look_t::m_rows ) == 16 * ( k_look_rows - 3 ) );

	struct gpu_t {
		bool m_tried = false, m_ready = false;
		ID3D11Buffer *m_vb = nullptr, *m_ib = nullptr, *m_cb_camera = nullptr, *m_cb_bones = nullptr, *m_cb_look = nullptr;
		ID3D11InputLayout* m_layout = nullptr;
		ID3D11VertexShader* m_vs    = nullptr;
		ID3D11PixelShader* m_ps     = nullptr;
		ID3D11ShaderResourceView* m_textures[ std::size( data::k_materials ) ][ 3 ]{ };
		ID3D11ShaderResourceView* m_patterns[ std::size( data::k_patterns ) ]{ };
		ID3D11ShaderResourceView *m_white = nullptr, *m_flat_normal = nullptr;
		ID3D11SamplerState* m_sampler                = nullptr;
		ID3D11RasterizerState *m_cull = nullptr, *m_solid = nullptr, *m_wire = nullptr;
		ID3D11BlendState *m_alpha = nullptr, *m_add = nullptr, *m_premultiplied = nullptr;
		ID3D11DepthStencilState *m_depth_write = nullptr, *m_depth_test = nullptr;

		/* per size: msaa colour + depth, resolved into out[ 3 ] */
		UINT m_width = 0, m_height = 0, m_samples = 1;
		ID3D11Texture2D *m_ms_color = nullptr, *m_ms_depth = nullptr;
		ID3D11RenderTargetView* m_ms_rtv = nullptr;
		ID3D11DepthStencilView* m_ms_dsv = nullptr;
		n_fx::target_t m_out[ 3 ]{ };
	} g_gpu{ };

	template < class T >
	void drop( T*& p )
	{
		if ( p )
			p->Release( );
		p = nullptr;
	}

	void release_size( )
	{
		drop( g_gpu.m_ms_color );
		drop( g_gpu.m_ms_depth );
		drop( g_gpu.m_ms_rtv );
		drop( g_gpu.m_ms_dsv );
		for ( n_fx::target_t& t : g_gpu.m_out )
			t.release( );
		g_gpu.m_width = g_gpu.m_height = 0;
	}

	ID3DBlob* compile( const char* entry, const char* target, const bool vertex )
	{
		const n_fx::compile_fn compile = n_fx::compiler( );
		if ( !compile )
			return nullptr;
		const D3D_SHADER_MACRO defines[] = { { vertex ? "STAGE_VS" : "STAGE_PS", "1" }, { nullptr, nullptr } };
		ID3DBlob *blob = nullptr, *errors = nullptr;
		if ( FAILED( compile( k_shader, std::strlen( k_shader ), "esp_preview_model", defines, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors ) ) ) {
			MESSAGE_ERROR( "[esp] preview model %s: %s", entry, errors ? static_cast< const char* >( errors->GetBufferPointer( ) ) : "D3DCompile missing / failed" );
			drop( blob );
		}
		drop( errors );
		return blob;
	}

	ID3D11Buffer* buffer( ID3D11Device* device, const UINT bytes, const UINT bind, const void* init )
	{
		D3D11_BUFFER_DESC desc{ };
		desc.ByteWidth      = bytes;
		desc.Usage          = init ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
		desc.BindFlags      = bind;
		desc.CPUAccessFlags = init ? 0 : D3D11_CPU_ACCESS_WRITE;
		D3D11_SUBRESOURCE_DATA sub{ init, 0, 0 };
		ID3D11Buffer* out = nullptr;
		return SUCCEEDED( device->CreateBuffer( &desc, init ? &sub : nullptr, &out ) ) ? out : nullptr;
	}

	ID3D11ShaderResourceView* texture( ID3D11Device* device, ID3D11DeviceContext* context, const int w, const int h, const std::uint8_t* bgra )
	{
		D3D11_TEXTURE2D_DESC desc{ };
		desc.Width            = static_cast< UINT >( w );
		desc.Height           = static_cast< UINT >( h );
		desc.MipLevels        = 0;
		desc.ArraySize        = 1;
		desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		desc.MiscFlags        = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		ID3D11Texture2D* tex  = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		if ( SUCCEEDED( device->CreateTexture2D( &desc, nullptr, &tex ) ) && SUCCEEDED( device->CreateShaderResourceView( tex, nullptr, &srv ) ) ) {
			context->UpdateSubresource( tex, 0, nullptr, bgra, static_cast< UINT >( w ) * 4, 0 );
			context->GenerateMips( srv );
		}
		drop( tex );
		return srv;
	}

	ID3D11ShaderResourceView* texture( ID3D11Device* device, ID3D11DeviceContext* context, const data::texture_t& file, const bool red_only = false )
	{
		std::vector< std::uint8_t > bgra;
		int w = 0, h = 0;
		if ( !n_oldhuds::decode_image( std::vector< std::uint8_t >( file.data, file.data + file.size ), w, h, bgra ) )
			return nullptr;
		for ( std::size_t i = 0; red_only && i < bgra.size( ); i += 4 )
			bgra[ i ] = bgra[ i + 1 ] = 0;
		return texture( device, context, w, h, bgra.data( ) );
	}

	bool create( ID3D11Device* device, ID3D11DeviceContext* context )
	{
		ID3DBlob* vs = compile( "vs_main", "vs_4_0", true );
		ID3DBlob* ps = compile( "ps_main", "ps_4_0", false );
		bool ok = vs && ps && SUCCEEDED( device->CreateVertexShader( vs->GetBufferPointer( ), vs->GetBufferSize( ), nullptr, &g_gpu.m_vs ) ) &&
		          SUCCEEDED( device->CreatePixelShader( ps->GetBufferPointer( ), ps->GetBufferSize( ), nullptr, &g_gpu.m_ps ) );
		if ( ok ) {
			const D3D11_INPUT_ELEMENT_DESC layout[] = {
				{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TANGENT", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};
			ok = SUCCEEDED( device->CreateInputLayout( layout, static_cast< UINT >( std::size( layout ) ), vs->GetBufferPointer( ), vs->GetBufferSize( ), &g_gpu.m_layout ) );
		}
		drop( vs );
		drop( ps );
		if ( !ok )
			return false;

		g_gpu.m_vb        = buffer( device, sizeof( data::k_vertices ), D3D11_BIND_VERTEX_BUFFER, data::k_vertices );
		g_gpu.m_ib        = buffer( device, sizeof( data::k_indices ), D3D11_BIND_INDEX_BUFFER, data::k_indices );
		g_gpu.m_cb_camera = buffer( device, 64, D3D11_BIND_CONSTANT_BUFFER, nullptr );
		g_gpu.m_cb_bones  = buffer( device, data::k_joint_count * 3 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr );
		g_gpu.m_cb_look   = buffer( device, k_look_rows * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr );
		bool images = true;
		for ( std::size_t i = 0; i < std::size( data::k_materials ); ++i )
			for ( int k = 0; k < 3; ++k )
				images = ( g_gpu.m_textures[ i ][ k ] = texture( device, context, data::k_materials[ i ][ k ] ) ) && images;
		for ( std::size_t i = 0; i < std::size( data::k_patterns ); ++i )
			images = ( g_gpu.m_patterns[ i ] = texture( device, context, data::k_patterns[ i ].file, data::k_patterns[ i ].red_only ) ) && images;
		constexpr std::uint8_t white[ 4 ] = { 255, 255, 255, 255 }, normal[ 4 ] = { 0, 128, 0, 128 }; // default_normal_tga_f93ac262, raw texel
		g_gpu.m_white       = texture( device, context, 1, 1, white );
		g_gpu.m_flat_normal = texture( device, context, 1, 1, normal );

		D3D11_SAMPLER_DESC sampler{ };
		sampler.Filter        = D3D11_FILTER_ANISOTROPIC;
		sampler.MaxAnisotropy = 8;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sampler.MaxLOD        = D3D11_FLOAT32_MAX;
		device->CreateSamplerState( &sampler, &g_gpu.m_sampler );

		D3D11_RASTERIZER_DESC raster{ };
		raster.FillMode        = D3D11_FILL_SOLID;
		raster.CullMode        = D3D11_CULL_BACK;
		raster.FrontCounterClockwise = TRUE; // gltf winding, the axis swap keeps it
		raster.DepthClipEnable = TRUE;
		raster.MultisampleEnable     = TRUE;
		raster.AntialiasedLineEnable = TRUE;
		device->CreateRasterizerState( &raster, &g_gpu.m_cull );
		raster.CullMode = D3D11_CULL_NONE;
		device->CreateRasterizerState( &raster, &g_gpu.m_solid );
		raster.FillMode = D3D11_FILL_WIREFRAME;
		device->CreateRasterizerState( &raster, &g_gpu.m_wire );

		/* shader output is premultiplied */
		D3D11_BLEND_DESC blend{ };
		D3D11_RENDER_TARGET_BLEND_DESC& rt = blend.RenderTarget[ 0 ];
		rt.BlendEnable           = TRUE;
		rt.SrcBlend              = D3D11_BLEND_ONE;
		rt.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOp               = D3D11_BLEND_OP_ADD;
		rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
		rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		device->CreateBlendState( &blend, &g_gpu.m_alpha );
		rt.DestBlend      = D3D11_BLEND_ONE;
		rt.DestBlendAlpha = D3D11_BLEND_ONE;
		device->CreateBlendState( &blend, &g_gpu.m_add );

		D3D11_DEPTH_STENCIL_DESC depth{ };
		depth.DepthEnable    = TRUE;
		depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		depth.DepthFunc      = D3D11_COMPARISON_LESS_EQUAL;
		device->CreateDepthStencilState( &depth, &g_gpu.m_depth_write );
		depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		device->CreateDepthStencilState( &depth, &g_gpu.m_depth_test );

		UINT quality = 0;
		g_gpu.m_samples = SUCCEEDED( device->CheckMultisampleQualityLevels( DXGI_FORMAT_R8G8B8A8_UNORM, 4, &quality ) ) && quality ? 4 : 1;

		ok = g_gpu.m_vb && g_gpu.m_ib && g_gpu.m_cb_camera && g_gpu.m_cb_bones && g_gpu.m_cb_look && g_gpu.m_sampler && g_gpu.m_cull && g_gpu.m_solid && g_gpu.m_wire && g_gpu.m_alpha &&
		     g_gpu.m_add && g_gpu.m_depth_write && g_gpu.m_depth_test && images && g_gpu.m_white && g_gpu.m_flat_normal;
		MESSAGE_INFO( "[esp] preview model: %s ( %d verts, %d materials, %d patterns, msaa %u )", ok ? "ready" : "create FAILED", data::k_vertex_count,
		              static_cast< int >( std::size( data::k_materials ) ), static_cast< int >( std::size( data::k_patterns ) ), g_gpu.m_samples );
		return ok;
	}

	bool ensure_size( ID3D11Device* device, const UINT width, const UINT height )
	{
		if ( g_gpu.m_width == width && g_gpu.m_height == height && g_gpu.m_ms_rtv )
			return true;
		release_size( );
		D3D11_TEXTURE2D_DESC desc{ };
		desc.Width            = width;
		desc.Height           = height;
		desc.MipLevels        = 1;
		desc.ArraySize        = 1;
		desc.Format           = DXGI_FORMAT_R8G8B8A8_TYPELESS;
		desc.SampleDesc.Count = g_gpu.m_samples;
		desc.BindFlags        = D3D11_BIND_RENDER_TARGET;
		/* srgb view: blends in linear light like the game, the resolved copy is read back as plain gamma bytes */
		D3D11_RENDER_TARGET_VIEW_DESC rtv{ };
		rtv.Format        = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		rtv.ViewDimension = g_gpu.m_samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
		if ( FAILED( device->CreateTexture2D( &desc, nullptr, &g_gpu.m_ms_color ) ) || FAILED( device->CreateRenderTargetView( g_gpu.m_ms_color, &rtv, &g_gpu.m_ms_rtv ) ) )
			return release_size( ), false;
		desc.Format    = DXGI_FORMAT_D24_UNORM_S8_UINT;
		desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if ( FAILED( device->CreateTexture2D( &desc, nullptr, &g_gpu.m_ms_depth ) ) || FAILED( device->CreateDepthStencilView( g_gpu.m_ms_depth, nullptr, &g_gpu.m_ms_dsv ) ) )
			return release_size( ), false;
		for ( n_fx::target_t& t : g_gpu.m_out )
			if ( !t.ensure( device, width, height, DXGI_FORMAT_R8G8B8A8_UNORM ) )
				return release_size( ), false;
		g_gpu.m_width  = width;
		g_gpu.m_height = height;
		return true;
	}

	void upload( ID3D11DeviceContext* context, ID3D11Buffer* target, const void* src, const std::size_t bytes )
	{
		D3D11_MAPPED_SUBRESOURCE mapped{ };
		if ( FAILED( context->Map( target, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped ) ) )
			return;
		std::memcpy( mapped.pData, src, bytes );
		context->Unmap( target, 0 );
	}

	/* rgba = layer colour, gamma bytes. weapon = the gun part only, else the agent only */
	void draw_pass( ID3D11DeviceContext* context, const look_t& look, const std::uint32_t rgba, const float eye[ 3 ], const bool weapon )
	{
		float rows[ k_look_rows ][ 4 ]{ };
		for ( int i = 0; i < 3; ++i ) {
			rows[ 0 ][ i ]               = look.m_tint[ i ] * to_linear( ( ( rgba >> ( 8 * i ) ) & 255 ) / 255.f );
			rows[ k_look_rows - 1 ][ i ] = eye[ i ];
		}
		rows[ 0 ][ 3 ] = look.m_tint[ 3 ] * ( rgba >> 24 ) / 255.f;
		rows[ 1 ][ 0 ] = static_cast< float >( look.m_kind );
		rows[ 1 ][ 1 ] = look.m_additive ? 2.f : look.m_alpha ? 1.f : 0.f;
		rows[ 1 ][ 2 ] = look.m_metal;
		rows[ 1 ][ 3 ] = static_cast< float >( static_cast< double >( GetTickCount64( ) % 600000 ) / 1000.0 );
		std::memcpy( rows[ 2 ], look.m_rows, sizeof( float ) * 4 * ( k_look_rows - 3 ) );
		upload( context, g_gpu.m_cb_look, rows, sizeof( rows ) );

		const float factor[ 4 ]{ };
		context->OMSetBlendState( look.m_additive ? g_gpu.m_add : g_gpu.m_alpha, factor, 0xffffffffu );
		context->OMSetDepthStencilState( !look.m_alpha && !look.m_additive ? g_gpu.m_depth_write : g_gpu.m_depth_test, 0 );
		context->RSSetState( look.m_wire ? g_gpu.m_wire : look.m_backfaces ? g_gpu.m_solid : g_gpu.m_cull );

		ID3D11ShaderResourceView* slots[ 6 ];
		for ( int i = 0; i < 6; ++i )
			slots[ i ] = look.m_slots[ i ] >= 0 ? g_gpu.m_patterns[ look.m_slots[ i ] ] : i == 1 ? g_gpu.m_flat_normal : g_gpu.m_white;
		const int last = static_cast< int >( std::size( data::k_parts ) ) - 1;
		for ( int p = weapon ? last : 0; p < ( weapon ? last + 1 : last ); ++p ) {
			const data::part_t& part = data::k_parts[ p ];
			if ( look.m_kind == look_t::textured )
				std::copy_n( g_gpu.m_textures[ part.material ], 3, slots );
			context->PSSetShaderResources( 0, 6, slots );
			context->DrawIndexed( static_cast< UINT >( part.index_count ), static_cast< UINT >( part.first_index ), 0 );
		}
	}
}

const char* n_preview_model::joint_name( const int j ) { return j >= 0 && j < k_joints ? data::k_joint_names[ j ] : ""; }

int n_preview_model::joint_parent( const int j ) { return j >= 0 && j < k_joints ? data::k_joint_parent[ j ] : -1; }

n_preview_model::pose_t n_preview_model::bind_pose( )
{
	pose_t out;
	for ( int j = 0; j < k_joints; ++j ) {
		for ( int i = 0; i < 3; ++i )
			out.bones[ j ].pos[ i ] = data::k_bind_pose[ j ][ i ];
		for ( int i = 0; i < 4; ++i )
			out.bones[ j ].rot[ i ] = data::k_bind_pose[ j ][ 3 + i ];
	}
	return out;
}

n_preview_model::pose_t n_preview_model::pose_at( const unsigned long long ms )
{
	float cycle = 0.f;
	for ( const int clip : k_sequence )
		cycle += anim::k_clips[ clip ].duration;
	float t = static_cast< float >( static_cast< double >( ms % static_cast< unsigned long long >( cycle * 1000.f ) ) / 1000.0 );
	int step = 0;
	while ( step + 1 < static_cast< int >( std::size( k_sequence ) ) && t >= anim::k_clips[ k_sequence[ step ] ].duration ) {
		t -= anim::k_clips[ k_sequence[ step ] ].duration;
		++step;
	}
	pose_t out;
	clip_pose( k_sequence[ step ], t, out );
	if ( t < k_fade ) {
		/* crossfade out of the previous clip's last pose */
		const int prev = k_sequence[ ( step + static_cast< int >( std::size( k_sequence ) ) - 1 ) % static_cast< int >( std::size( k_sequence ) ) ];
		pose_t from;
		clip_pose( prev, anim::k_clips[ prev ].duration, from );
		const float f = t / k_fade;
		for ( int j = 0; j < k_joints; ++j )
			out.bones[ j ] = blend( from.bones[ j ], out.bones[ j ], f );
	}
	return out;
}

bool n_preview_model::render( const unsigned int width, const unsigned int height, const pose_t& pose, const float view_proj[ 4 ][ 4 ], const float eye[ 3 ],
                              ID3D11ShaderResourceView* out[ 3 ] )
{
	out[ 0 ] = out[ 1 ] = out[ 2 ] = nullptr;
	if ( g_released.load( ) || !width || !height || width > 4096 || height > 4096 )
		return false;
	std::lock_guard lock( n_fx::g_lock );
	if ( n_fx::g_dead || !n_fx::acquire( ) )
		return false;
	ID3D11Device* const device         = n_fx::device( );
	ID3D11DeviceContext* const context = n_fx::context( );
	if ( !device || !context )
		return false;
	if ( !g_gpu.m_tried ) {
		g_gpu.m_tried = true;
		g_gpu.m_ready = create( device, context );
	}
	if ( !g_gpu.m_ready || !ensure_size( device, width, height ) )
		return false;

	float skin[ k_joints ][ 12 ];
	for ( int j = 0; j < k_joints; ++j )
		n_preview_pose::skin_matrix( pose.bones[ j ], data::k_inverse_bind[ j ], skin[ j ] );

	n_materials::chams_layer_t layers[ 2 ][ chams_max_layers ]{ };
	int counts[ 2 ]{ };
	n_materials::chams_preview_layers( false, layers[ 0 ], counts[ 0 ] );
	n_materials::chams_preview_layers( true, layers[ 1 ], counts[ 1 ] );

	const n_fx::state_guard_t guard( context );
	ID3D11Buffer* saved_vs_cb[ 2 ]{ };
	context->VSGetConstantBuffers( 0, 2, saved_vs_cb );

	upload( context, g_gpu.m_cb_camera, view_proj, 64 );
	upload( context, g_gpu.m_cb_bones, skin, sizeof( skin ) );

	const UINT stride = data::k_vertex_stride, offset = 0;
	context->IASetInputLayout( g_gpu.m_layout );
	context->IASetVertexBuffers( 0, 1, &g_gpu.m_vb, &stride, &offset );
	context->IASetIndexBuffer( g_gpu.m_ib, DXGI_FORMAT_R16_UINT, 0 );
	context->IASetPrimitiveTopology( D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
	ID3D11Buffer* const vs_cb[ 2 ] = { g_gpu.m_cb_camera, g_gpu.m_cb_bones };
	context->VSSetShader( g_gpu.m_vs, nullptr, 0 );
	context->VSSetConstantBuffers( 0, 2, vs_cb );
	context->GSSetShader( nullptr, nullptr, 0 );
	context->HSSetShader( nullptr, nullptr, 0 );
	context->DSSetShader( nullptr, nullptr, 0 );
	context->PSSetShader( g_gpu.m_ps, nullptr, 0 );
	context->PSSetConstantBuffers( 0, 1, &g_gpu.m_cb_look );
	context->PSSetSamplers( 0, 1, &g_gpu.m_sampler );
	const D3D11_VIEWPORT viewport{ 0.f, 0.f, static_cast< float >( width ), static_cast< float >( height ), 0.f, 1.f };
	context->RSSetViewports( 1, &viewport );

	/* side 2 = plain silhouette for glow / inner glow: chams alpha ( fresnel ) must not shape the outline. no visible layers = side 0 already is it */
	for ( int side = 0; side < 3; ++side ) {
		/* occluded side without layers = nothing there, like the game */
		if ( side == 1 && !counts[ 1 ] )
			continue;
		if ( side == 2 && !counts[ 0 ] ) {
			out[ 2 ] = out[ 0 ];
			continue;
		}
		const float clear[ 4 ]{ };
		context->ClearRenderTargetView( g_gpu.m_ms_rtv, clear );
		context->ClearDepthStencilView( g_gpu.m_ms_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.f, 0 );
		context->OMSetRenderTargets( 1, &g_gpu.m_ms_rtv, g_gpu.m_ms_dsv );
		/* enemy chams match the pawn only, the held gun keeps its own look */
		static const look_t s_original{ };
		if ( side != 1 )
			draw_pass( context, s_original, 0xffffffffu, eye, true );
		if ( side == 2 || !counts[ side ] )
			draw_pass( context, s_original, 0xffffffffu, eye, false );
		for ( int i = 0; side < 2 && i < counts[ side ]; ++i ) {
			const int style          = layers[ side ][ i ].style;
			const std::uint32_t rgba = layers[ side ][ i ].rgba;
			draw_pass( context, style >= 1 ? chams_look( style - 1, side == 1, ( rgba >> 24 ) == 255 ) : s_original, rgba, eye, false );
		}
		if ( g_gpu.m_samples > 1 )
			context->ResolveSubresource( g_gpu.m_out[ side ].m_texture, 0, g_gpu.m_ms_color, 0, DXGI_FORMAT_R8G8B8A8_UNORM );
		else
			context->CopyResource( g_gpu.m_out[ side ].m_texture, g_gpu.m_ms_color );
		out[ side ] = g_gpu.m_out[ side ].m_srv;
	}

	context->VSSetConstantBuffers( 0, 2, saved_vs_cb );
	for ( ID3D11Buffer*& b : saved_vs_cb )
		drop( b );
	return out[ 0 ] != nullptr;
}

/* no g_lock: runs inside imgui's render, everything here is render thread only */
void n_preview_model::premultiplied_blend( const ImDrawList*, const ImDrawCmd* )
{
	ID3D11Device* const device         = n_fx::device( );
	ID3D11DeviceContext* const context = n_fx::context( );
	if ( g_released.load( ) || n_fx::g_dead || !device || !context )
		return;
	if ( !g_gpu.m_premultiplied ) {
		D3D11_BLEND_DESC blend{ };
		D3D11_RENDER_TARGET_BLEND_DESC& rt = blend.RenderTarget[ 0 ];
		rt.BlendEnable           = TRUE;
		rt.SrcBlend              = D3D11_BLEND_ONE;
		rt.DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOp               = D3D11_BLEND_OP_ADD;
		rt.SrcBlendAlpha         = D3D11_BLEND_ONE;
		rt.DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if ( FAILED( device->CreateBlendState( &blend, &g_gpu.m_premultiplied ) ) )
			return;
	}
	const float factor[ 4 ]{ };
	context->OMSetBlendState( g_gpu.m_premultiplied, factor, 0xffffffffu );
}

void n_preview_model::release( )
{
	std::lock_guard lock( n_fx::g_lock );
	g_released.store( true );
	release_size( );
	drop( g_gpu.m_vb );
	drop( g_gpu.m_ib );
	drop( g_gpu.m_cb_camera );
	drop( g_gpu.m_cb_bones );
	drop( g_gpu.m_cb_look );
	drop( g_gpu.m_layout );
	drop( g_gpu.m_vs );
	drop( g_gpu.m_ps );
	for ( auto& maps : g_gpu.m_textures )
		for ( ID3D11ShaderResourceView*& t : maps )
			drop( t );
	for ( ID3D11ShaderResourceView*& t : g_gpu.m_patterns )
		drop( t );
	drop( g_gpu.m_white );
	drop( g_gpu.m_flat_normal );
	drop( g_gpu.m_cull );
	drop( g_gpu.m_sampler );
	drop( g_gpu.m_solid );
	drop( g_gpu.m_wire );
	drop( g_gpu.m_alpha );
	drop( g_gpu.m_add );
	drop( g_gpu.m_premultiplied );
	drop( g_gpu.m_depth_write );
	drop( g_gpu.m_depth_test );
	g_gpu.m_tried = g_gpu.m_ready = false;
}
