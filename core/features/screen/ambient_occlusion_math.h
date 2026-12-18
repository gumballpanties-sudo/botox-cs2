#pragma once
#include "reflections_math.h"

/* botox csgo ambient occlusion on cs2 scene depth, no game / d3d deps: ambient_occlusion.cpp and checks/motion_blur_test.cpp share it.
   passes: normals ( n_reflections_math::k_normals_shader: xyz, view z; w -1 = sky / gun / past the fade ) -> half size depth -> occlusion at render size
   -> blur + composite, blended right into the picture. gpu 2060 super: 0.20 ms 720p, 0.45 ms 1080p ( plain csgo pass order 0.30 / 0.65 ).
   c0..c3 inverse view proj, c4..c6 ray of depth texel 0,0 + step per texel x, y ( length 1 along view z ), c8 = { frame w, h, depth w, h }, c9 = { samples, bias, gun range, fade end }, c10 eye, c11 color rgba,
   c12 = { occlusion w, h, tan x / tan y, radius as uv at z 1 }, c13 = { -1 / radius^2, max radius uv }, c14 = { blur, strength, fade start, 1 / fade length },
   c15 = { fog start, 1 / fog length, fog opacity, only occlusion }, c16 = { smokes on, 1 / solid smoke length, eye in smoke, fog exponent },
   c17..c22 smokes xyz, radius */
namespace n_ambient_occlusion_math
{
	inline constexpr int k_smokes = 6;
	inline constexpr int k_rows   = 17 + k_smokes;

	/* p = depth texel. everything relative to the eye, 1 / view z is linear in depth */
#define AO_RAYS SSR_COMMON \
		"#ifdef MS\n" \
		"#define DEPTH(p) scene_depth.Load(p,0)\n" \
		"#else\n" \
		"#define DEPTH(p) scene_depth.Load(int3(p,0))\n" \
		"#endif\n" \
		"float inv_z(float2 p){return c3.z*DEPTH(int2(p))+c3.w;}\n" \
		"float3 ray(float2 p){return c4.xyz+c5.xyz*p.x+c6.xyz*p.y;}\n"

	/* every 2nd depth texel as 1 / view z, 16 bit: scattered taps miss the cache far less. a tap keeps its own texel's ray = still on its surface */
	inline constexpr char k_half_shader[] = AO_RAYS
		"float4 main(float2 uv:TEXCOORD0):COLOR0{return inv_z(floor(uv*ceil(c8.zw*0.5))*2.0);}\n";

	/* s0 = normals, s1 = half. points sit on depth texel centres: off centre they leave their own surface at flat angles */
	inline constexpr char k_occlusion_shader[] = AO_RAYS
		"float4 main(float2 at:TEXCOORD0):COLOR0{\n"
		"float2 top=c8.zw-1.0,c=min(floor(at*c8.zw),top);\n"
		"float4 nd=tex2Dpt(s0,(c+0.5)/c8.zw);\n"
		"if(nd.w<0.0)return 0.0;\n"
		"float z=1.0/inv_z(c);float3 n=nd.xyz,p=ray(c)*z+n*(z*0.0015);\n"
		"float2 rad=min(c12.w/z,c13.y)*float2(1.0,c12.z)*c8.zw;\n"
		"float jit=frac(52.9829189*frac(dot(at*c12.xy,float2(0.06711056,0.00583715))))*6.2831853;\n"
		"float ao=0.0;\n"
		"float2 dir;sincos(1.19998162+jit,dir.y,dir.x);\n"
		"[loop]for(float s=0.5;s<c9.x;s+=1.0){\n"
		"float2 q=floor(clamp(c+0.5+dir*rad*sqrt(s/c9.x),0.0,top)*0.5);\n"
		"dir=float2(dir.x*-0.73736888-dir.y*0.67549029,dir.x*0.67549029+dir.y*-0.73736888);\n"
		"float h=s1.Load(int3(q,0)).r;\n"
		"float3 v=ray(q*2.0)/h,d=v-p;float v2=dot(d,d);\n"
		"ao+=h>1e-7&&dot(v,v)>=c9.z*c9.z?saturate(1.0+c13.x*v2)*saturate(dot(d,n)*rsqrt(v2+1e-6)-c9.y):0.0;}\n"
		"return sqrt(saturate(ao/((1.0-c9.y)*c9.x)*2.0)).xxxx;}\n";

	/* s0 = occlusion, s1 = normals. alpha blended: rgb = color, a = how much */
	inline constexpr char k_composite_shader[] = SSR_COMMON
		"static const float2 k_taps[8]={float2(1.5,0.5),float2(-1.5,-0.5),float2(-0.5,1.5),float2(0.5,-1.5),"
		"float2(1.5,2.5),float2(-1.5,-2.5),float2(-2.5,1.5),float2(2.5,-1.5)};\n"
		"float4 main(float2 uv:TEXCOORD0):COLOR0{\n"
		"float4 nd=tex2Dpt(s1,uv);\n"
		"if(nd.w<0.0)return float4(1.0,1.0,1.0,c15.w);\n"
		"float z=nd.w,ao=tex2D(s0,uv).r,sum=1.0;\n"
		"[unroll]for(int i=0;i<8;i++){\n"
		"float2 t=uv+k_taps[i]/c12.xy*c14.x;\n"
		"float4 m=tex2Dpt(s1,t);\n"
		"float w=m.w<0.0?0.0:saturate(1.0-abs(m.w-z)/(z*0.05+1.0))*saturate(dot(m.xyz,nd.xyz)*16.0-15.0);\n"
		"ao+=tex2D(s0,t).r*w;sum+=w;}\n"
		"ao/=sum;ao*=ao;\n"
		"ao=1.0-pow(saturate(1.0-ao),c14.y);\n"
		"ao*=1.0-saturate((z-c14.z)*c14.w);\n"
		"ao*=1.0-pow(saturate((z-c15.x)*c15.y),c16.w)*c15.z;\n"
		"if(c16.x>0.5){\n"
		"float4 smokes[6]={c17,c18,c19,c20,c21,c22};\n"
		"float3 p=pos_at(uv)-c10.xyz;float dd=dot(p,p),smoked=0.0;\n"
		"[unroll]for(int j=0;j<6;j++){\n"
		"float3 cc=smokes[j].xyz-c10.xyz;float t=dot(cc,p)/dd;float3 q=p*t-cc;\n"
		"float h=sqrt(max(smokes[j].w*smokes[j].w-dot(q,q),0.0)/dd);\n"
		"smoked+=max(min(t+h,1.0)-max(t-h,0.0),0.0)*sqrt(dd);}\n"
		"ao*=1.0-saturate(smoked*c16.y);}\n"
		"ao*=1.0-c16.z;\n"
		"if(c15.w>0.5)return float4((1.0-ao).xxx,1.0);\n"
		"return float4(c11.rgb,ao*c11.a);}\n";

	/* game thread snapshot */
	struct scene_t {
		float m_fog_start = 0.f, m_fog_end = 0.f, m_fog_opacity = 0.f, m_fog_exponent = 1.f;
		float m_smoke[ k_smokes ][ 4 ]{ }; /* world xyz, radius */
		int m_smoke_count = 0;
	};

	struct settings_t {
		float m_radius     = 40.f;
		float m_intensity  = 1.6f;
		float m_bias       = 0.2f;
		float m_blur       = 1.f;
		float m_fade_start = 1200.f;
		float m_fade_end   = 3000.f;
		float m_gun_range  = 54.f; /* 0 = viewmodel gets it too */
		int m_samples      = 12;
		float m_color[ 4 ]{ 0.f, 0.f, 0.f, 1.f };
		bool m_debug = false;
	};

	/* false = singular matrix */
	inline bool constants( const float view_proj[ 4 ][ 4 ], const float width, const float height, const float occlusion_width, const float occlusion_height,
	                       const float depth_width, const float depth_height, const settings_t& set, const scene_t& scene, float block[ k_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_rows );
		float inverse[ 4 ][ 4 ];
		if ( !n_motion_blur_math::invert4( view_proj, inverse ) || !n_motion_blur_math::eye_from_view_proj( view_proj, block[ 10 ] ) )
			return false;
		std::memcpy( block[ 0 ], inverse, sizeof( inverse ) );
		block[ 8 ][ 0 ] = width, block[ 8 ][ 1 ] = height, block[ 8 ][ 2 ] = depth_width, block[ 8 ][ 3 ] = depth_height;

		const auto ray = [ & ]( const float x, const float y, float out[ 3 ] ) {
			const float n[ 4 ] = { ( x + 0.5f ) / depth_width * 2.f - 1.f, 1.f - ( y + 0.5f ) / depth_height * 2.f, 0.5f, 1.f };
			float w[ 4 ];
			for ( int r = 0; r < 4; ++r )
				w[ r ] = inverse[ r ][ 0 ] * n[ 0 ] + inverse[ r ][ 1 ] * n[ 1 ] + inverse[ r ][ 2 ] * n[ 2 ] + inverse[ r ][ 3 ];
			for ( int c = 0; c < 3; ++c )
				out[ c ] = w[ c ] - block[ 10 ][ c ] * w[ 3 ];
		};
		const float last_x = std::max( depth_width - 1.f, 1.f ), last_y = std::max( depth_height - 1.f, 1.f );
		float right[ 3 ], down[ 3 ];
		ray( 0.f, 0.f, block[ 4 ] );
		ray( last_x, 0.f, right );
		ray( 0.f, last_y, down );
		for ( int c = 0; c < 3; ++c ) {
			block[ 5 ][ c ] = ( right[ c ] - block[ 4 ][ c ] ) / last_x;
			block[ 6 ][ c ] = ( down[ c ] - block[ 4 ][ c ] ) / last_y;
		}

		const float radius     = std::max( set.m_radius, 1.f );
		const float fade_start = std::max( set.m_fade_start, 0.f ), fade_end = std::max( set.m_fade_end, fade_start + 1.f );
		block[ 9 ][ 0 ] = static_cast< float >( std::clamp( set.m_samples, 4, 64 ) );
		block[ 9 ][ 1 ] = std::clamp( set.m_bias, 0.f, 0.8f );
		block[ 9 ][ 2 ] = std::max( set.m_gun_range, 0.f );
		block[ 9 ][ 3 ] = fade_end;
		std::memcpy( block[ 11 ], set.m_color, sizeof( set.m_color ) );

		/* row length 0 / 3 = 1 / tan( half fov x ), row 1 = y */
		const auto length = [ & ]( const int row ) { return std::sqrt( n_motion_blur_math::dot3( view_proj[ row ], view_proj[ row ] ) ); };
		block[ 12 ][ 0 ]  = occlusion_width, block[ 12 ][ 1 ] = occlusion_height;
		block[ 12 ][ 2 ]  = length( 1 ) / length( 0 );
		block[ 12 ][ 3 ]  = radius * 0.5f * length( 0 ) / length( 3 );
		block[ 13 ][ 0 ]  = -1.f / ( radius * radius );
		block[ 13 ][ 1 ]  = 0.1f;

		block[ 14 ][ 0 ] = std::max( set.m_blur, 0.f );
		block[ 14 ][ 1 ] = std::max( set.m_intensity, 0.f );
		block[ 14 ][ 2 ] = fade_start;
		block[ 14 ][ 3 ] = 1.f / ( fade_end - fade_start );

		const bool fog   = scene.m_fog_opacity > 0.f && scene.m_fog_end > scene.m_fog_start;
		block[ 15 ][ 0 ] = scene.m_fog_start;
		block[ 15 ][ 1 ] = fog ? 1.f / ( scene.m_fog_end - scene.m_fog_start ) : 0.f;
		block[ 15 ][ 2 ] = fog ? std::min( scene.m_fog_opacity, 1.f ) : 0.f;
		block[ 15 ][ 3 ] = set.m_debug ? 1.f : 0.f;
		block[ 16 ][ 1 ] = 1.f / ( 0.7f * 166.f );
		block[ 16 ][ 3 ] = std::max( scene.m_fog_exponent, 0.01f );
		for ( int i = 0; i < std::min( scene.m_smoke_count, k_smokes ); ++i ) {
			const float* const smoke = scene.m_smoke[ i ];
			const float to[ 3 ]      = { smoke[ 0 ] - block[ 10 ][ 0 ], smoke[ 1 ] - block[ 10 ][ 1 ], smoke[ 2 ] - block[ 10 ][ 2 ] };
			if ( n_motion_blur_math::dot3( to, to ) <= smoke[ 3 ] * smoke[ 3 ] )
				block[ 16 ][ 2 ] = 1.f;
			block[ 16 ][ 0 ] = 1.f;
			std::memcpy( block[ 17 + i ], smoke, sizeof( float ) * 4 );
		}
		return true;
	}
}
