#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "gun_sample.h"

/* true motion blur math + shaders, no game / d3d deps: motion_blur.cpp and checks/motion_blur_test.cpp share it */
namespace n_motion_blur_math
{
/* scene depth -> world point + gun test. t8 = depth, c0..c3 inverse view proj now, c8 = { target w, h, depth w, h }, c9.z gun range, c10 = { eye, gun slice }.
   the game draws the viewmodel into its own slice of the depth buffer ( viewport 0 .. 0.1, the world never gets that close ): slice known = exact mask,
   else closer than c9.z ( takes walls you hug too ) */
#define MB_DEPTH_COMMON                                                                                                                                            \
	"#ifdef MS\n"                                                                                                                                                  \
	"Texture2DMS<float> scene_depth:register(t8);\n"                                                                                                               \
	"float depth_at(float2 uv){return scene_depth.Load(int2(min(uv*c8.zw,c8.zw-1.0)),0);}\n"                                                                       \
	"#else\n"                                                                                                                                                      \
	"Texture2D<float> scene_depth:register(t8);\n"                                                                                                                 \
	"float depth_at(float2 uv){return scene_depth.Load(int3(min(uv*c8.zw,c8.zw-1.0),0));}\n"                                                                       \
	"#endif\n"                                                                                                                                                     \
	"float4 world_at(float2 uv){float4 n=float4(uv.x*2.0-1.0,1.0-uv.y*2.0,depth_at(uv),1.0);"                                                                     \
	"return float4(dot(c0,n),dot(c1,n),dot(c2,n),dot(c3,n));}"                                                                                                     \
	"bool gun_at(float4 w){return length(w.xyz-c10.xyz*w.w)<c9.z*abs(w.w);}\n"                                                                                     \
	"bool gun_at(float2 uv){return c10.w>0.0?depth_at(uv)<c10.w:gun_at(world_at(uv));}\n"

	/* true motion blur = frame blend: s0 frame now, s1 float history ( rgb gamma space, a = how much gun it holds ).
	   c12 = { world weight, gamma, 1 / gamma, gun weight }, c13.x = history valid ( new texture may hold NaN ).
	   GUN: c0..c11 = depth rows, gun pixels ( now or in the history, + 1 px around: soft edge pixels hold gun colour ) take the gun weight */
	inline constexpr char k_blend_shader[] = "#ifdef GUN\n" MB_DEPTH_COMMON "float gun_now(float2 uv){float2 p=1.0/c8.xy;"
	                                         "return gun_at(uv)||gun_at(saturate(uv+float2(p.x,0.0)))||gun_at(saturate(uv-float2(p.x,0.0)))||"
	                                         "gun_at(saturate(uv+float2(0.0,p.y)))||gun_at(saturate(uv-float2(0.0,p.y)))?1.0:0.0;}\n"
	                                         "#else\n"
	                                         "float gun_now(float2 uv){return 0.0;}\n"
	                                         "#endif\n"
	                                         "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                         "float3 now=pow(saturate(tex2Dpt(s0,uv).rgb),c12.y);"
	                                         "float g=gun_now(uv);"
	                                         "if(c13.x<0.5)return float4(now,g);"
	                                         "float4 h=tex2Dpt(s1,uv);"
	                                         "float k=lerp(c12.x,c12.w,max(g,saturate(h.a)));"
	                                         "return float4(lerp(now,h.rgb,k),lerp(g,h.a,k));}";
	inline constexpr char k_resolve_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                           "return float4(pow(saturate(tex2Dpt(s1,uv).rgb),c12.z),tex2Dpt(s0,uv).a);}";

	inline constexpr char k_tint_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{return tex2Dpt(s0,uv)*float4(1.0,0.35,0.35,1.0);}";

	inline constexpr float k_pi = 3.14159265f;

	struct camera_t {
		float m_origin[ 3 ]{ };
		float m_angles[ 3 ]{ };
	};

	/* rows: right, up, forward ( view x, y, z ) */
	inline void view_basis( const float angles[ 3 ], float basis[ 3 ][ 3 ] )
	{
		const float pitch = angles[ 0 ] * k_pi / 180.f, yaw = angles[ 1 ] * k_pi / 180.f, roll = angles[ 2 ] * k_pi / 180.f;
		const float sp = std::sin( pitch ), cp = std::cos( pitch ), sy = std::sin( yaw ), cy = std::cos( yaw ), sr = std::sin( roll ), cr = std::cos( roll );

		basis[ 0 ][ 0 ] = -sr * sp * cy + cr * sy;
		basis[ 0 ][ 1 ] = -sr * sp * sy - cr * cy;
		basis[ 0 ][ 2 ] = -sr * cp;
		basis[ 1 ][ 0 ] = cr * sp * cy + sr * sy;
		basis[ 1 ][ 1 ] = cr * sp * sy - sr * cy;
		basis[ 1 ][ 2 ] = cr * cp;
		basis[ 2 ][ 0 ] = cp * cy;
		basis[ 2 ][ 1 ] = cp * sy;
		basis[ 2 ][ 2 ] = -sp;
	}

	inline float normalize_angle( float angle )
	{
		angle = std::fmod( angle, 360.f );
		if ( angle > 180.f )
			angle -= 360.f;
		if ( angle < -180.f )
			angle += 360.f;
		return angle;
	}

	inline float dot3( const float a[ 3 ], const float b[ 3 ] )
	{
		return a[ 0 ] * b[ 0 ] + a[ 1 ] * b[ 1 ] + a[ 2 ] * b[ 2 ];
	}

	/* engine widens the 4:3 fov hor+ for the real aspect */
	inline void fov_tangents( const float fov, const float aspect, float& tan_x, float& tan_y )
	{
		const float base = std::tan( std::clamp( fov, 1.f, 170.f ) * 0.5f * k_pi / 180.f );
		tan_x            = base * aspect * 0.75f;
		tan_y            = base * 0.75f;
	}

	/* ---- true motion blur = frame blend ---- */

	/* exp decay: a frame fades to 1 / e after `trail` seconds at any fps */
	inline float blend_weight( const float frame_seconds, const float trail_seconds )
	{
		if ( frame_seconds <= 0.f || trail_seconds <= 0.f )
			return 0.f;
		return std::min( std::exp( -frame_seconds / trail_seconds ), 0.98f );
	}

	inline constexpr int k_blend_rows = 14;

	/* rows 12 + 13 only: rows 0..11 = depth_constants for the GUN variant, else unused */
	inline void blend_constants( const float world_weight, const float gun_weight, const float gamma_in, const bool history, float block[ k_blend_rows ][ 4 ] )
	{
		const float gamma = std::clamp( gamma_in, 1.f, 10.f );
		block[ 12 ][ 0 ]  = world_weight;
		block[ 12 ][ 1 ]  = gamma;
		block[ 12 ][ 2 ]  = 1.f / gamma;
		block[ 12 ][ 3 ]  = gun_weight;
		block[ 13 ][ 0 ]  = history ? 1.f : 0.f;
		block[ 13 ][ 1 ] = block[ 13 ][ 2 ] = block[ 13 ][ 3 ] = 0.f;
	}

	/* ---- depth reprojection streak ( after the blend, so the gun smear never enters the history ): every pixel's own screen motion since the last frame ----
	   t8 = scene depth copy. c0..c3 = inverse view proj now, c4..c7 = view proj last frame ( Math::ViewMatrix rows, clip = row . ( p, 1 ) ),
	   c8 = { target w, h, depth w, h }, c9 = { motion -> streak scale, max streak px, gun range units, max taps }, c10 = { eye now, gun depth slice },
	   c11 = { debug view, gun streak x camera turn, bone proxies, bone amount }.
	   w of the rebuilt point = 0 for sky at infinity: stays a direction, rotation still smears it. gun = moves with the camera:
	   it only gets the turn part ( its eye direction through last frame's view ), x c11.y. world taps landing on the gun keep the centre ( no gun drag ).
	   taps = streak px ( capped ), per pixel jitter hides the steps.
	   viewmodel bones ( gun_tracker_t, botox csgo viewmodel_bones.h ): c12 = uv box the gun can smear into ( world pixels only, gun pixels always take the
	   field ), c13 = { viewmodel fov tan x, y, near, far }, cx = per proxy { centre }, { 3 rows: camera space now -> one shutter back }.
	   gun pixel = its camera space point ( own slice depth ) moved by the rigid bones near it, weight 1 / distance ^ 4: rotation and part edges come out right.
	   bone motion under 1 px at 720p = still gun, full from 3: idle drift sat on the 0.5 px cutoff and flickered.
	   no slice / world pixel beside the gun = point on its ray closest to the bones instead.
	   world pixels near the gun first find the gun along that guess, then use that gun pixel's real motion: they take the gun's colour for the share of the
	   shutter it covers them. debug motion view: proxies now white, back yellow, red / green = streak, blue = gun */
	inline constexpr char k_depth_shader[] = MB_DEPTH_COMMON
		"float2 vm_uv(float3 q){return float2(0.5+0.5*q.x/(q.z*c13.x),0.5-0.5*q.y/(q.z*c13.y));}\n"
		"float2 gun_field(float2 uv,bool on_gun){int n=(int)c11.z;float3 ray=float3((uv.x*2.0-1.0)*c13.x,(1.0-uv.y*2.0)*c13.y,1.0);float z;"
		"if(on_gun&&c10.w>0.0)z=c13.z*c13.w/(c13.w-saturate(depth_at(uv)/c10.w)*(c13.w-c13.z));"
		"else{float3 r=normalize(ray);float zs=0.0;float ws=0.0;"
		"[loop]for(int i=0;i<n;i++){float s=max(dot(r,cx[i*4].xyz),1.0);float3 d=r*s-cx[i*4].xyz;float dd=dot(d,d);float w=1.0/(dd*dd+0.02);zs+=w*s;ws+=w;}"
		"z=zs/ws*r.z;}"
		"float4 p=float4(ray*z,1.0);float3 q=0.0;float sum=0.0;"
		"[loop]for(int k=0;k<n;k++){float3 d=p.xyz-cx[k*4].xyz;float dd=dot(d,d);float w=1.0/(dd*dd+0.02);"
		"q+=w*float3(dot(cx[k*4+1],p),dot(cx[k*4+2],p),dot(cx[k*4+3],p));sum+=w;}"
		"q/=sum;if(q.z<0.5)return 0.0;"
		"float2 v=(uv-vm_uv(q))*c8.xy;v*=c11.w*smoothstep(1.0,3.0,length(v)*720.0/c8.y);float l=length(v);return l>c9.y?v*(c9.y/l):v;}\n"
		"float4 main(float2 uv:TEXCOORD0):COLOR0{"
		"float4 cen=tex2Dpt(s0,uv);"
		"float4 w=world_at(uv);"
		"bool gun=gun_at(uv);"
		"float4 q=gun?float4((w.xyz-c10.xyz*w.w)*sign(w.w),0.0):w.w<0.0?float4(w.xyz-c10.xyz*w.w,0.0):w;"
		"float4 p=float4(dot(c4,q),dot(c5,q),dot(c6,q),dot(c7,q));"
		"float k=gun?c11.y:1.0;"
		"float2 vel=0.0;"
		"if(k>0.0&&p.w>1e-6){float2 prev=float2(p.x/p.w*0.5+0.5,0.5-p.y/p.w*0.5);vel=(uv-prev)*c8.xy*c9.x*k;}"
		"float2 gv=0.0;"
		"if(c11.z>0.5&&(gun||(all(uv>=c12.xy)&&all(uv<=c12.zw))))gv=gun_field(uv,gun);"
		"if(gun)vel+=gv;"
		"float l=length(vel);"
		"if(l>c9.y){vel*=c9.y/l;l=c9.y;}"
		"if(c11.x>1.5){"
		"[loop]for(int i=0;i<(int)c11.z;i++){float3 c=cx[i*4].xyz;float4 c1=float4(c,1.0);"
		"float3 b=float3(dot(cx[i*4+1],c1),dot(cx[i*4+2],c1),dot(cx[i*4+3],c1));"
		"if(c.z>1.0&&length((uv-vm_uv(c))*c8.xy)<3.0)return float4(1.0,1.0,1.0,cen.a);"
		"if(b.z>1.0&&length((uv-vm_uv(b))*c8.xy)<3.0)return float4(1.0,1.0,0.0,cen.a);}"
		"return float4(saturate(abs(vel)/max(c9.y,1.0)),gun?1.0:0.0,cen.a);}"
		"if(c11.x>0.5){float d=length(w.xyz-c10.xyz*w.w)/max(abs(w.w),1e-9);float g=saturate(1.0-log2(1.0+d)/13.0);"
		"return float4(gun?float3(1.0,0.25,0.25):g.xxx,cen.a);}"
		"float j=frac(52.9829189*frac(dot(uv*c8.xy,float2(0.06711056,0.00583715))));"
		"float3 col=cen.rgb;"
		"if(l>=0.5){"
		"int taps=(int)clamp(ceil(l),2.0,c9.w);"
		"float3 acc=0.0;"
		"[loop]for(int i=0;i<taps;i++){"
		"float2 t=saturate(uv+vel/c8.xy*(((float)i+j)/(float)taps-0.5));"
		"acc+=(!gun&&gun_at(t))?cen.rgb:tex2Dlod(s0,float4(t,0,0)).rgb;}"
		"col=acc/(float)taps;}"
		"if(!gun&&dot(gv,gv)>=0.25){"
		"[loop]for(int i=0;i<12;i++){float o=((float)(i/2)+0.5)/12.0*(i%2?1.0:-1.0)*1.5;float2 t=saturate(uv+gv/c8.xy*o);"
		"if(gun_at(t)){gv=gun_field(t,true);break;}}"
		"float gl=length(gv);"
		"if(gl>=0.5){"
		"int taps=(int)clamp(ceil(gl),2.0,c9.w);"
		"float3 g=0.0;float hits=0.0;"
		"[loop]for(int m=0;m<taps;m++){"
		"float2 t=saturate(uv+gv/c8.xy*(((float)m+j)/(float)taps-0.5));"
		"if(gun_at(t)){g+=tex2Dlod(s0,float4(t,0,0)).rgb;hits+=1.0;}}"
		"if(hits>0.0)col=lerp(col,g/hits,hits/(float)taps);}}"
		"return float4(col,cen.a);}";
	inline constexpr int k_depth_rows = 12;

	/* row-major 4x4, false = singular */
	inline bool invert4( const float m[ 4 ][ 4 ], float out[ 4 ][ 4 ] )
	{
		double a[ 4 ][ 8 ];
		for ( int r = 0; r < 4; ++r )
			for ( int c = 0; c < 8; ++c )
				a[ r ][ c ] = c < 4 ? m[ r ][ c ] : ( c - 4 == r ? 1.0 : 0.0 );

		for ( int col = 0; col < 4; ++col ) {
			int pivot = col;
			for ( int r = col + 1; r < 4; ++r )
				if ( std::fabs( a[ r ][ col ] ) > std::fabs( a[ pivot ][ col ] ) )
					pivot = r;
			if ( std::fabs( a[ pivot ][ col ] ) < 1e-12 )
				return false;
			for ( int c = 0; c < 8; ++c )
				std::swap( a[ col ][ c ], a[ pivot ][ c ] );
			const double inv = 1.0 / a[ col ][ col ];
			for ( int c = 0; c < 8; ++c )
				a[ col ][ c ] *= inv;
			for ( int r = 0; r < 4; ++r ) {
				if ( r == col )
					continue;
				const double f = a[ r ][ col ];
				for ( int c = 0; c < 8; ++c )
					a[ r ][ c ] -= f * a[ col ][ c ];
			}
		}

		for ( int r = 0; r < 4; ++r )
			for ( int c = 0; c < 4; ++c )
				out[ r ][ c ] = static_cast< float >( a[ r ][ c + 4 ] );
		return true;
	}

	struct depth_settings_t {
		float m_scale     = 1.f;  /* streak = motion since last frame x this */
		float m_max_px    = 40.f;
		float m_gun_range = 40.f; /* gun test until its slice is known */
		int m_taps        = 32;
		int m_debug       = 0;    /* 1 depth, 2 motion */
		float m_gun_streak = 0.f; /* gun smear x camera turn, 0 = sharp */
		float m_gun_slice  = 0.f; /* gun draws end at this buffer depth, 0 = unknown */
	};

	/* frame seconds since the last streak frame, strength 1 = 1 / 120 s shutter ( 180 deg at 60 fps ) */
	inline float streak_scale( const float frame_seconds, const float strength )
	{
		if ( frame_seconds <= 0.f )
			return 0.f;
		return std::clamp( std::max( strength, 0.f ) * ( 1.f / 120.f ) / frame_seconds, 0.f, 20.f );
	}

	/* past view proj ring: streak motion measured over the whole shutter, one frame = per frame mouse count jitter = streak length flickers */
	struct vp_history_t {
		static constexpr int k_size = 64;
		double m_time[ k_size ]{ };
		float m_vp[ k_size ][ 4 ][ 4 ]{ };
		int m_head = 0, m_count = 0;

		void clear( ) { m_count = 0; }

		void push( const double time, const float vp[ 4 ][ 4 ] )
		{
			m_head           = ( m_head + 1 ) % k_size;
			m_time[ m_head ] = time;
			std::memcpy( m_vp[ m_head ], vp, sizeof( float ) * 16 );
			m_count = std::min( m_count + 1, k_size );
		}

		/* newest entry at least `shutter` old, else oldest. -1 = empty */
		int pick( const double now, const double shutter ) const
		{
			int idx = -1;
			for ( int i = 0; i < m_count; ++i ) {
				idx = ( m_head - i + k_size ) % k_size;
				if ( now - m_time[ idx ] >= shutter )
					break;
			}
			return idx;
		}
	};

	/* ---- viewmodel bones ( botox csgo viewmodel_bones.h ) ----
	   history = local to the arms root bone, so only the animation moves them: walk bob, sway, landing dip and camera never blur the gun
	   ( csgo: ride local ). both ends of the streak go through the same placement: root -> pose the bones were built on ( last hook placement,
	   post-hook game offsets ride along ) -> arms pose placed now -> camera it was placed from */

	/* where a bone's motion counts: several spots along the barrel, else the far end follows a hand. offsets in the bone's own axes ( wpn x = barrel ) */
	struct gun_proxy_t {
		int m_bone;
		float m_offset[ 3 ];
	};
	inline constexpr gun_proxy_t k_gun_spots[] = { { 1, { -10.f, 0.f, -2.f } }, { 1, { -2.f, 0.f, -2.f } }, { 1, { 6.f, 0.f, -2.f } }, { 1, { 14.f, 0.f, -2.f } },
		                                           { 1, { 22.f, 0.f, -2.f } },  { 2, { } },                 { 3, { } },                { 4, { } },
		                                           { 5, { } },                  { 6, { } },                 { 7, { } },                { 8, { 5.f, 0.f, 0.f } },
		                                           { 9, { -5.f, 0.f, 0.f } } };
	inline constexpr int k_gun_proxies  = static_cast< int >( std::size( k_gun_spots ) );
	inline constexpr int k_streak_rows = 32 + k_gun_proxies * 4;

	inline float dist2( const float a[ 3 ], const float b[ 3 ] )
	{
		const float d[ 3 ] = { a[ 0 ] - b[ 0 ], a[ 1 ] - b[ 1 ], a[ 2 ] - b[ 2 ] };
		return dot3( d, d );
	}

	/* camera space ( right, up, forward ) -> uv. false = behind / at the eye */
	inline bool camera_to_uv( const float p[ 3 ], const float tan_x, const float tan_y, float uv[ 2 ] )
	{
		if ( p[ 2 ] < 1.f || tan_x <= 0.f || tan_y <= 0.f )
			return false;
		uv[ 0 ] = 0.5f + 0.5f * p[ 0 ] / ( p[ 2 ] * tan_x );
		uv[ 1 ] = 0.5f - 0.5f * p[ 1 ] / ( p[ 2 ] * tan_y );
		return true;
	}

	/* shader block, camera space. per proxy: centre, then rows now -> one shutter back */
	struct gun_out_t {
		int m_count = 0;
		float m_center[ k_gun_proxies ][ 3 ]{ };
		float m_back[ k_gun_proxies ][ 3 ][ 4 ]{ };
		float m_rect[ 4 ]{ }; /* uv box of the proxies, now and back */
		float m_tan[ 2 ]{ };
		float m_widest = 0.f; /* log: longest proxy move in uv */
	};

	class gun_tracker_t
	{
		static constexpr int k_history = 64;
		/* root local, axes in columns */
		struct pose_t {
			float m_pos[ 3 ], m_axis[ 3 ][ 3 ];
		};
		const void* m_model = nullptr;
		unsigned m_gun      = 0xFFFFFFFFu;
		int m_settle        = 0;
		unsigned m_set[ k_history ]{ }; /* bones each entry holds */
		int m_head = 0, m_filled = 0;
		double m_time[ k_history ]{ };
		pose_t m_local[ k_history ][ k_gun_bones ]{ };

		/* lerp + gram-schmidt: fine for the small turn between two frames */
		static pose_t blend( const pose_t& a, const pose_t& b, const float t )
		{
			pose_t out;
			for ( int r = 0; r < 3; ++r ) {
				out.m_pos[ r ] = a.m_pos[ r ] + ( b.m_pos[ r ] - a.m_pos[ r ] ) * t;
				for ( int c = 0; c < 3; ++c )
					out.m_axis[ r ][ c ] = a.m_axis[ r ][ c ] + ( b.m_axis[ r ][ c ] - a.m_axis[ r ][ c ] ) * t;
			}
			for ( int c = 0; c < 3; ++c ) {
				for ( int prior = 0; prior < c; ++prior ) {
					float along = 0.f;
					for ( int r = 0; r < 3; ++r )
						along += out.m_axis[ r ][ c ] * out.m_axis[ r ][ prior ];
					for ( int r = 0; r < 3; ++r )
						out.m_axis[ r ][ c ] -= along * out.m_axis[ r ][ prior ];
				}
				float length = 0.f;
				for ( int r = 0; r < 3; ++r )
					length += out.m_axis[ r ][ c ] * out.m_axis[ r ][ c ];
				length = std::sqrt( length );
				if ( length < 1e-4f )
					return a;
				for ( int r = 0; r < 3; ++r )
					out.m_axis[ r ][ c ] /= length;
			}
			return out;
		}

	public:
		int m_resets = 0; /* log */

		void reset( )
		{
			m_filled = 0;
			m_model  = nullptr;
		}

		/* false = nothing to draw. shutter in seconds, tan = viewmodel fov tangents */
		bool update( const gun_sample_t& s, const double shutter, const float tan_x, const float tan_y, gun_out_t& out )
		{
			out = { };
			float ride[ 3 ][ 3 ];
			const gun_bone_t& root = s.m_bones[ 0 ];
			if ( !root.m_ready || !quat_axes( root.m_quat, ride ) || tan_x <= 0.f || tan_y <= 0.f )
				return false;

			pose_t now[ k_gun_bones ]{ };
			unsigned set = 0;
			for ( int b = 1; b < k_gun_bones; ++b ) {
				const gun_bone_t& bone = s.m_bones[ b ];
				float axis[ 3 ][ 3 ];
				if ( !bone.m_ready || !quat_axes( bone.m_quat, axis ) )
					continue;
				const float d[ 3 ] = { bone.m_pos[ 0 ] - root.m_pos[ 0 ], bone.m_pos[ 1 ] - root.m_pos[ 1 ], bone.m_pos[ 2 ] - root.m_pos[ 2 ] };
				for ( int r = 0; r < 3; ++r ) {
					now[ b ].m_pos[ r ] = dot3( ride[ r ], d );
					for ( int c = 0; c < 3; ++c )
						now[ b ].m_axis[ r ][ c ] = dot3( ride[ r ], axis[ c ] );
				}
				set |= 1u << b;
			}
			if ( !set )
				return false;
			/* bones come one call late: the new gun's pose shows up on the next one */
			if ( s.m_model != m_model || s.m_gun != m_gun ) {
				m_model  = s.m_model;
				m_gun    = s.m_gun;
				m_settle = 2;
				++m_resets;
			}
			if ( m_settle > 0 ) {
				--m_settle;
				m_filled = 0;
			}

			/* anim swap / reset, long gap: never blend across it. fastest bone in the game's 475 viewmodel clips = 1716 u/s */
			if ( m_filled > 0 ) {
				const double gap = s.m_time - m_time[ m_head ];
				const float most = 2.f + 2000.f * static_cast< float >( gap );
				bool popped      = gap <= 0.0 || gap > 0.1;
				for ( int b = 1; b < k_gun_bones && !popped; ++b )
					popped = ( set & m_set[ m_head ] ) >> b & 1u && dist2( now[ b ].m_pos, m_local[ m_head ][ b ].m_pos ) > most * most;
				if ( popped ) {
					m_filled = 0;
					++m_resets;
				}
			}
			m_head           = ( m_head + 1 ) % k_history;
			m_time[ m_head ] = s.m_time;
			m_set[ m_head ]  = set;
			std::memcpy( m_local[ m_head ], now, sizeof( now ) );
			m_filled = std::min( m_filled + 1, k_history );

			/* one shutter back, lerped. history shorter = its oldest */
			const double target = s.m_time - std::max( shutter, 0.0 );
			int newer = m_head, older = m_head;
			float t   = 0.f;
			for ( int back = 1; back < m_filled; ++back ) {
				const int idx = ( m_head - back + k_history ) % k_history;
				older         = idx;
				if ( m_time[ idx ] > target ) {
					newer = idx;
					continue;
				}
				const double span = m_time[ newer ] - m_time[ idx ];
				t                 = span > 1e-9 ? static_cast< float >( std::clamp( ( m_time[ newer ] - target ) / span, 0.0, 1.0 ) ) : 1.f;
				break;
			}

			/* root local -> camera space: turn x p + shift */
			const float* const built_origin = s.m_have_built ? s.m_built_origin : s.m_node_origin;
			float node[ 3 ][ 3 ], arms[ 3 ][ 3 ], camera[ 3 ][ 3 ], turn[ 3 ][ 3 ], shift[ 3 ];
			view_basis( s.m_have_built ? s.m_built_angles : s.m_node_angles, node );
			view_basis( s.m_arms_angles, arms );
			view_basis( s.m_camera_angles, camera );
			const auto to_camera = [ & ]( const float d[ 3 ], float e[ 3 ] ) {
				const float local[ 3 ] = { dot3( node[ 0 ], d ), dot3( node[ 1 ], d ), dot3( node[ 2 ], d ) };
				float w[ 3 ];
				for ( int c = 0; c < 3; ++c )
					w[ c ] = local[ 0 ] * arms[ 0 ][ c ] + local[ 1 ] * arms[ 1 ][ c ] + local[ 2 ] * arms[ 2 ][ c ];
				for ( int r = 0; r < 3; ++r )
					e[ r ] = dot3( camera[ r ], w );
			};
			for ( int c = 0; c < 3; ++c ) {
				float column[ 3 ];
				to_camera( ride[ c ], column );
				for ( int r = 0; r < 3; ++r )
					turn[ r ][ c ] = column[ r ];
			}
			const float from_built[ 3 ] = { root.m_pos[ 0 ] - built_origin[ 0 ], root.m_pos[ 1 ] - built_origin[ 1 ], root.m_pos[ 2 ] - built_origin[ 2 ] };
			const float from_eye[ 3 ]   = { s.m_arms_origin[ 0 ] - s.m_camera_origin[ 0 ], s.m_arms_origin[ 1 ] - s.m_camera_origin[ 1 ], s.m_arms_origin[ 2 ] - s.m_camera_origin[ 2 ] };
			to_camera( from_built, shift );
			for ( int r = 0; r < 3; ++r )
				shift[ r ] += dot3( camera[ r ], from_eye );
			const auto place = [ & ]( const pose_t& pose, const float offset[ 3 ], float e[ 3 ] ) {
				float p[ 3 ];
				for ( int r = 0; r < 3; ++r )
					p[ r ] = pose.m_pos[ r ] + dot3( pose.m_axis[ r ], offset );
				for ( int r = 0; r < 3; ++r )
					e[ r ] = dot3( turn[ r ], p ) + shift[ r ];
			};

			out.m_tan[ 0 ]  = tan_x;
			out.m_tan[ 1 ]  = tan_y;
			out.m_rect[ 0 ] = out.m_rect[ 1 ] = 1e9f;
			out.m_rect[ 2 ] = out.m_rect[ 3 ] = -1e9f;
			for ( const gun_proxy_t& spot : k_gun_spots ) {
				if ( !( ( set & m_set[ newer ] & m_set[ older ] ) >> spot.m_bone & 1u ) )
					continue;
				const pose_t& is = now[ spot.m_bone ];
				const pose_t was = blend( m_local[ newer ][ spot.m_bone ], m_local[ older ][ spot.m_bone ], t );
				float* const at  = out.m_center[ out.m_count ];
				float back[ 3 ];
				place( is, spot.m_offset, at );
				place( was, spot.m_offset, back );

				/* axes now / back in camera space, rows = back x now ^ T */
				float a[ 3 ][ 3 ], b[ 3 ][ 3 ];
				for ( int r = 0; r < 3; ++r )
					for ( int c = 0; c < 3; ++c ) {
						a[ r ][ c ] = turn[ r ][ 0 ] * is.m_axis[ 0 ][ c ] + turn[ r ][ 1 ] * is.m_axis[ 1 ][ c ] + turn[ r ][ 2 ] * is.m_axis[ 2 ][ c ];
						b[ r ][ c ] = turn[ r ][ 0 ] * was.m_axis[ 0 ][ c ] + turn[ r ][ 1 ] * was.m_axis[ 1 ][ c ] + turn[ r ][ 2 ] * was.m_axis[ 2 ][ c ];
					}
				for ( int r = 0; r < 3; ++r ) {
					float* const row = out.m_back[ out.m_count ][ r ];
					for ( int c = 0; c < 3; ++c )
						row[ c ] = dot3( b[ r ], a[ c ] );
					row[ 3 ] = back[ r ] - dot3( row, at );
				}
				++out.m_count;

				float uv[ 4 ];
				const bool seen = camera_to_uv( at, tan_x, tan_y, uv ), seen_back = camera_to_uv( back, tan_x, tan_y, uv + 2 );
				for ( int c = seen ? 0 : 2; c < ( seen_back ? 4 : 2 ); c += 2 ) {
					out.m_rect[ 0 ] = std::min( out.m_rect[ 0 ], uv[ c ] );
					out.m_rect[ 1 ] = std::min( out.m_rect[ 1 ], uv[ c + 1 ] );
					out.m_rect[ 2 ] = std::max( out.m_rect[ 2 ], uv[ c ] );
					out.m_rect[ 3 ] = std::max( out.m_rect[ 3 ], uv[ c + 1 ] );
				}
				if ( seen && seen_back && at[ 2 ] > 8.f )
					out.m_widest = std::max( out.m_widest, std::hypot( uv[ 0 ] - uv[ 2 ], uv[ 1 ] - uv[ 3 ] ) );
			}
			return out.m_count > 0;
		}
	};

	/* streak block rows 11.zw, 12, 13, 32.., after depth_constants. no proxies / amount 0 = gun bones off.
	   rect grows by the longest streak + 0.1 uv: the mesh reaches past its outer bones */
	inline void gun_constants( const gun_out_t* gun, const float amount, const float near_z, const float far_z, const float width, const float height, const float max_px,
	                           float block[ k_streak_rows ][ 4 ] )
	{
		block[ 11 ][ 2 ] = block[ 11 ][ 3 ] = 0.f;
		std::memset( block[ 12 ], 0, sizeof( float ) * 4 * ( k_streak_rows - 12 ) );
		if ( !gun || gun->m_count <= 0 || amount <= 0.f )
			return;
		const int n      = std::min( gun->m_count, k_gun_proxies );
		block[ 11 ][ 2 ] = static_cast< float >( n );
		block[ 11 ][ 3 ] = amount;
		const float mu = max_px / std::max( width, 1.f ) + 0.1f, mv = max_px / std::max( height, 1.f ) + 0.1f;
		block[ 12 ][ 0 ] = gun->m_rect[ 0 ] - mu;
		block[ 12 ][ 1 ] = gun->m_rect[ 1 ] - mv;
		block[ 12 ][ 2 ] = gun->m_rect[ 2 ] + mu;
		block[ 12 ][ 3 ] = gun->m_rect[ 3 ] + mv;
		block[ 13 ][ 0 ] = gun->m_tan[ 0 ];
		block[ 13 ][ 1 ] = gun->m_tan[ 1 ];
		block[ 13 ][ 2 ] = near_z;
		block[ 13 ][ 3 ] = far_z;
		for ( int i = 0; i < n; ++i ) {
			std::memcpy( block[ 32 + i * 4 ], gun->m_center[ i ], sizeof( float ) * 3 );
			std::memcpy( block[ 33 + i * 4 ], gun->m_back[ i ], sizeof( float ) * 12 );
		}
	}

	/* camera = the point where clip x, y and w are all 0 ( rows 0, 1, 3 ). false = singular */
	inline bool eye_from_view_proj( const float m[ 4 ][ 4 ], float eye[ 3 ] )
	{
		const int rows[ 3 ] = { 0, 1, 3 };
		double a[ 3 ][ 3 ], b[ 3 ];
		for ( int i = 0; i < 3; ++i ) {
			for ( int c = 0; c < 3; ++c )
				a[ i ][ c ] = m[ rows[ i ] ][ c ];
			b[ i ] = -m[ rows[ i ] ][ 3 ];
		}
		const auto det3 = []( const double x[ 3 ][ 3 ] ) {
			return x[ 0 ][ 0 ] * ( x[ 1 ][ 1 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 1 ] ) - x[ 0 ][ 1 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 2 ] - x[ 1 ][ 2 ] * x[ 2 ][ 0 ] ) +
			       x[ 0 ][ 2 ] * ( x[ 1 ][ 0 ] * x[ 2 ][ 1 ] - x[ 1 ][ 1 ] * x[ 2 ][ 0 ] );
		};
		const double det = det3( a );
		if ( std::fabs( det ) < 1e-12 )
			return false;
		for ( int c = 0; c < 3; ++c ) {
			double x[ 3 ][ 3 ];
			std::memcpy( x, a, sizeof( x ) );
			for ( int i = 0; i < 3; ++i )
				x[ i ][ c ] = b[ i ];
			eye[ c ] = static_cast< float >( det3( x ) / det );
		}
		return true;
	}

	/* eye comes out of the drawn frame's own matrix: the game thread is a step ahead by then, and a gun pixel rebuilds only ~8 u from the eye, so
	   one walked unit off = tens of px of fake gun streak that jumps with the thread timing */
	inline bool depth_constants(const float view_proj_now[ 4 ][ 4 ], const float view_proj_last[ 4 ][ 4 ], const float width, const float height,
	                             const float depth_width, const float depth_height, const depth_settings_t& set, float block[ k_depth_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_depth_rows );
		float inverse[ 4 ][ 4 ];
		if ( !invert4( view_proj_now, inverse ) || !eye_from_view_proj( view_proj_now, block[ 10 ] ) )
			return false;
		std::memcpy( block[ 0 ], inverse, sizeof( inverse ) );
		std::memcpy( block[ 4 ], view_proj_last, sizeof( float ) * 16 );
		block[ 8 ][ 0 ]  = width;
		block[ 8 ][ 1 ]  = height;
		block[ 8 ][ 2 ]  = depth_width;
		block[ 8 ][ 3 ]  = depth_height;
		block[ 9 ][ 0 ]  = set.m_scale;
		block[ 9 ][ 1 ]  = std::max( set.m_max_px, 1.f );
		block[ 9 ][ 2 ]  = std::max( set.m_gun_range, 0.f );
		block[ 9 ][ 3 ]  = static_cast< float >( std::clamp( set.m_taps, 4, 64 ) );
		block[ 10 ][ 3 ] = std::max( set.m_gun_slice, 0.f );
		block[ 11 ][ 0 ] = static_cast< float >( set.m_debug );
		block[ 11 ][ 1 ] = std::max( set.m_gun_streak, 0.f );
		return true;
	}

	/* cs2 draws the world into a slice of the depth buffer ( viewport 0 .. 0.95, 3d skybox 0.95 .. 1 ): z row -> what the buffer holds.
	   without it every distance is bent, worse the farther. behind the slice = rebuilt w below 0 */
	inline void fold_depth_range( float view_proj[ 4 ][ 4 ], const float low, const float high )
	{
		for ( int c = 0; c < 4; ++c )
			view_proj[ 2 ][ c ] = view_proj[ 3 ][ c ] * low + view_proj[ 2 ][ c ] * ( high - low );
	}
}
