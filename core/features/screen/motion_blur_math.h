#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

/* botox csgo motion blur math + shaders, no game / d3d deps: motion_blur.cpp and checks/motion_blur_test.cpp share it */
namespace n_motion_blur_math
{
	/* SDK motion_blur_ps2x.fxc, QUALITY 3. c0.x = mat_motion_blur_percent_of_screen_max / 100, c1 = $MotionBlurInternal */
	inline constexpr char k_classic_shader[] = "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                           "float2 fall=uv*2.0-1.0;"
	                                           "float2 roll=cross(float3(fall,0.0),float3(0.0,0.0,1.0)).xy;"
	                                           "float2 glob=c1.xy;glob.y=-glob.y;"
	                                           "fall*=dot(fall,fall);"
	                                           "fall*=-abs(c1.z);"
	                                           "roll*=c1.w;"
	                                           "float2 v=glob+fall+roll;"
	                                           "if(length(v)>c0.x)v=normalize(v)*c0.x;"
	                                           "float3 col=0.0;"
	                                           "float2 o=v/14.0;"
	                                           "[unroll]for(int x=0;x<15;x++)col+=tex2Dlod(s0,float4(uv+o*x,0,0)).rgb*(1.0/15.0);"
	                                           "return float4(col,tex2Dlod(s0,float4(uv,0,0)).a);}";

/* scene depth -> world point + gun test. t8 = depth, c0..c3 inverse view proj now, c8 = { target w, h, depth w, h }, c9.z gun range, c10 eye */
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
	"bool gun_at(float4 w){return length(w.xyz-c10.xyz*w.w)<c9.z*abs(w.w);}\n"

	/* true motion blur = frame blend: s0 frame now, s1 float history ( rgb gamma space, a = how much gun it holds ).
	   c12 = { world weight, gamma, 1 / gamma, gun weight }, c13.x = history valid ( new texture may hold NaN ).
	   GUN: c0..c11 = depth rows, gun pixels ( now or in the history ) take the gun weight */
	inline constexpr char k_blend_shader[] = "#ifdef GUN\n" MB_DEPTH_COMMON "float gun_now(float2 uv){return gun_at(world_at(uv))?1.0:0.0;}\n"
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
		float m_fov    = 90.f; /* CViewSetup: 4:3 fov */
		float m_aspect = 16.f / 9.f;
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

	/* ---- csgo "motion blur" ( screen.cpp on_draw_view_models ) ---- */

	struct classic_settings_t {
		bool m_forward             = false;
		float m_strength           = 2.f;
		float m_rotation_intensity = 1.f;
		float m_falling_intensity  = 0.f;
		float m_roll_intensity     = 0.3f;
		float m_falling_min        = 5.f;
		float m_falling_max        = 10.f;
	};

	struct classic_t {
		float m_previous_pitch = 0.f, m_previous_yaw = 0.f;
		float m_previous_position[ 3 ]{ };
		double m_last_time_update                = 0.0;
		double m_no_rotational_motion_blur_until = 0.0;

		void update( const camera_t& camera, const classic_settings_t& set, const double now, float out[ 4 ] )
		{
			const float falling_max = set.m_falling_max <= set.m_falling_min ? set.m_falling_min + 0.01f : set.m_falling_max;

			float basis[ 3 ][ 3 ];
			view_basis( camera.m_angles, basis );

			const float* const forward = basis[ 2 ];
			const float side[ 3 ]      = { -basis[ 0 ][ 0 ], -basis[ 0 ][ 1 ], -basis[ 0 ][ 2 ] };

			const float pitch = normalize_angle( camera.m_angles[ 0 ] ), yaw = normalize_angle( camera.m_angles[ 1 ] );

			const float position_change[ 3 ] = { this->m_previous_position[ 0 ] - camera.m_origin[ 0 ], this->m_previous_position[ 1 ] - camera.m_origin[ 1 ],
				                                 this->m_previous_position[ 2 ] - camera.m_origin[ 2 ] };

			const float time_elapsed = static_cast< float >( now - this->m_last_time_update );
			const float travelled    = std::sqrt( dot3( position_change, position_change ) );

			out[ 0 ] = out[ 1 ] = out[ 2 ] = out[ 3 ] = 0.f;

			if ( ( travelled > 30.f && time_elapsed >= 0.5f ) || time_elapsed > ( 1.f / 15.f ) ) {
			}
			else if ( travelled > 50.f )
				this->m_no_rotational_motion_blur_until = now + 1.0;
			else {
				float tan_x = 1.f, tan_y = 1.f;
				fov_tangents( camera.m_fov, camera.m_aspect, tan_x, tan_y );
				const float horizontal_fov = 2.f * std::atan( tan_x ) * 180.f / k_pi;
				const float vertical_fov   = horizontal_fov / std::max( camera.m_aspect, 0.01f );

				const float view_dot_motion = dot3( forward, position_change );
				out[ 2 ]                    = set.m_forward ? view_dot_motion : view_dot_motion * std::fabs( forward[ 2 ] );

				/* csgo picked previous + current on the +-180 wrap = wrong way there; the short way around is the same everywhere else */
				const float yaw_diff_original = normalize_angle( this->m_previous_yaw - yaw );

				const float side_dot_motion = dot3( side, position_change );
				float yaw_diff_adjusted     = yaw_diff_original + ( side_dot_motion / 3.f );

				if ( yaw_diff_original < 0.f )
					yaw_diff_adjusted = std::clamp( yaw_diff_adjusted, yaw_diff_original, 0.f );
				else
					yaw_diff_adjusted = std::clamp( yaw_diff_adjusted, 0.f, yaw_diff_original );

				const float undampened_yaw = yaw_diff_adjusted / horizontal_fov;
				out[ 0 ]                   = undampened_yaw * ( 1.f - ( std::fabs( pitch ) / 90.f ) );

				const float pitch_compensate_mask = 1.f - ( ( 1.f - std::fabs( forward[ 2 ] ) ) * ( 1.f - std::fabs( forward[ 2 ] ) ) );
				const float pitch_diff_original   = this->m_previous_pitch - pitch;
				float pitch_diff_adjusted         = pitch_diff_original;

				if ( pitch > 0.f )
					pitch_diff_adjusted = pitch_diff_original - ( ( view_dot_motion / 2.f ) * pitch_compensate_mask );
				else
					pitch_diff_adjusted = pitch_diff_original + ( ( view_dot_motion / 2.f ) * pitch_compensate_mask );

				if ( pitch_diff_original < 0.f )
					pitch_diff_adjusted = std::clamp( pitch_diff_adjusted, pitch_diff_original, 0.f );
				else
					pitch_diff_adjusted = std::clamp( pitch_diff_adjusted, 0.f, pitch_diff_original );

				out[ 1 ] = pitch_diff_adjusted / vertical_fov;

				const float pitch_ratio = std::fabs( pitch ) / 90.f;
				out[ 3 ]                = undampened_yaw * pitch_ratio * pitch_ratio * pitch_ratio;

				if ( time_elapsed > 0.f )
					out[ 2 ] /= time_elapsed * 30.f;
				else
					out[ 2 ] = 0.f;

				out[ 2 ] = std::clamp( ( std::fabs( out[ 2 ] ) - set.m_falling_min ) / ( falling_max - set.m_falling_min ), 0.f, 1.f ) *
				           ( out[ 2 ] >= 0.f ? 1.f : -1.f );
				out[ 2 ] /= 30.f;

				out[ 0 ] *= set.m_rotation_intensity * set.m_strength;
				out[ 1 ] *= set.m_rotation_intensity * set.m_strength;
				out[ 2 ] *= set.m_falling_intensity * set.m_strength;
				out[ 3 ] *= set.m_roll_intensity * set.m_strength;
			}

			if ( now < this->m_no_rotational_motion_blur_until ) {
				out[ 0 ] = 0.f;
				out[ 1 ] = 0.f;
				out[ 3 ] = 0.f;
			}
			else
				this->m_no_rotational_motion_blur_until = 0.0;

			std::memcpy( this->m_previous_position, camera.m_origin, sizeof( this->m_previous_position ) );
			this->m_previous_pitch   = pitch;
			this->m_previous_yaw     = yaw;
			this->m_last_time_update = now;
		}
	};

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

	/* ---- depth reprojection streak ( before the blend ): every pixel's own screen motion since the last frame ----
	   t8 = scene depth copy. c0..c3 = inverse view proj now, c4..c7 = view proj last frame ( Math::ViewMatrix rows, clip = row . ( p, 1 ) ),
	   c8 = { target w, h, depth w, h }, c9 = { motion -> streak scale, max streak px, gun range units, max taps }, c10 = eye now,
	   c11 = { debug view, gun streak x camera turn }.
	   w of the rebuilt point = 0 for sky at infinity: stays a direction, rotation still smears it. gun = closer than c9.z = moves with the camera:
	   it only gets the turn part ( its eye direction through last frame's view ), x c11.y. world taps landing on the gun keep the centre ( no gun drag ).
	   taps = streak px ( capped ), per pixel jitter hides the steps */
	inline constexpr char k_depth_shader[] = MB_DEPTH_COMMON "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                         "float4 cen=tex2Dpt(s0,uv);"
	                                         "float4 w=world_at(uv);"
	                                         "bool gun=gun_at(w);"
	                                         "float4 q=gun?float4((w.xyz-c10.xyz*w.w)*sign(w.w),0.0):w.w<0.0?float4(w.xyz-c10.xyz*w.w,0.0):w;"
	                                         "float4 p=float4(dot(c4,q),dot(c5,q),dot(c6,q),dot(c7,q));"
	                                         "float k=gun?c11.y:1.0;"
	                                         "float2 vel=0.0;"
	                                         "if(k>0.0&&p.w>1e-6){float2 prev=float2(p.x/p.w*0.5+0.5,0.5-p.y/p.w*0.5);vel=(uv-prev)*c8.xy*c9.x*k;}"
	                                         "float l=length(vel);"
	                                         "if(l>c9.y){vel*=c9.y/l;l=c9.y;}"
	                                         "if(c11.x>1.5)return float4(saturate(abs(vel)/max(c9.y,1.0)),gun?1.0:0.0,cen.a);"
	                                         "if(c11.x>0.5){float d=length(w.xyz-c10.xyz*w.w)/max(abs(w.w),1e-9);float g=saturate(1.0-log2(1.0+d)/13.0);"
	                                         "return float4(gun?float3(1.0,0.25,0.25):g.xxx,cen.a);}"
	                                         "if(l<0.5)return cen;"
	                                         "int taps=(int)clamp(ceil(l),2.0,c9.w);"
	                                         "float j=frac(52.9829189*frac(dot(uv*c8.xy,float2(0.06711056,0.00583715))));"
	                                         "float3 acc=0.0;"
	                                         "[loop]for(int i=0;i<taps;i++){"
	                                         "float2 t=saturate(uv+vel/c8.xy*(((float)i+j)/(float)taps-0.5));"
	                                         "acc+=(!gun&&gun_at(world_at(t)))?cen.rgb:tex2Dlod(s0,float4(t,0,0)).rgb;}"
	                                         "return float4(acc/(float)taps,cen.a);}";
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
		float m_gun_range = 40.f;
		int m_taps        = 32;
		int m_debug       = 0;    /* 1 depth, 2 motion */
		float m_gun_streak = 0.f; /* gun smear x camera turn, 0 = sharp */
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

	inline bool depth_constants(const float view_proj_now[ 4 ][ 4 ], const float view_proj_last[ 4 ][ 4 ], const float eye[ 3 ], const float width, const float height,
	                             const float depth_width, const float depth_height, const depth_settings_t& set, float block[ k_depth_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_depth_rows );
		float inverse[ 4 ][ 4 ];
		if ( !invert4( view_proj_now, inverse ) )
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
		std::memcpy( block[ 10 ], eye, sizeof( float ) * 3 );
		block[ 11 ][ 0 ] = static_cast< float >( set.m_debug );
		block[ 11 ][ 1 ] = std::max( set.m_gun_streak, 0.f );
		return true;
	}

	inline constexpr int k_classic_rows = 2;

	inline void classic_constants( const float values[ 4 ], float block[ k_classic_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_classic_rows );
		block[ 0 ][ 0 ] = 4.f / 100.f;
		std::memcpy( block[ 1 ], values, sizeof( float ) * 4 );
	}

	/* ---- colored ambient occlusion ( ambient_occlusion.cpp ): world point per pixel from scene depth, spiral taps around it ----
	   c0..c3 inverse view proj, c8 = { target w, h, depth w, h }, c9 = { radius units, max radius px, gun range, taps }, c10 = eye,
	   c11 = color rgba, c12 = { strength, debug, bias }. normal = cross of the shorter neighbour steps ( no halo at edges ), turned to the eye.
	   sky ( w 0 ) and gun pixels untouched. debug = occlusion grey, white = open */
	inline constexpr char k_ao_shader[] = MB_DEPTH_COMMON "float3 pos_at(float2 uv){float4 w=world_at(uv);return w.w<1e-9?float3(1e9,1e9,1e9):w.xyz/w.w;}\n"
	                                      "float4 main(float2 uv:TEXCOORD0):COLOR0{"
	                                      "float4 cen=tex2Dpt(s0,uv);"
	                                      "float4 w=world_at(uv);"
	                                      "if(w.w<1e-9||gun_at(w))return c12.y>0.5?float4(1.0,1.0,1.0,cen.a):cen;"
	                                      "float3 p=w.xyz/w.w;"
	                                      "float2 px=1.0/min(c8.xy,c8.zw);"
	                                      "float3 r=pos_at(uv+float2(px.x,0.0))-p,l=p-pos_at(uv-float2(px.x,0.0));"
	                                      "float3 u=pos_at(uv+float2(0.0,px.y))-p,d=p-pos_at(uv-float2(0.0,px.y));"
	                                      "float3 ex=dot(r,r)<dot(l,l)?r:l,ey=dot(u,u)<dot(d,d)?u:d;"
	                                      "float3 n=cross(ex,ey);n*=rsqrt(max(dot(n,n),1e-30));"
	                                      "if(dot(n,c10.xyz-p)<0.0)n=-n;"
	                                      "float foot=sqrt(min(dot(ex,ex),dot(ey,ey)));"
	                                      "float rpx=min(c9.x/max(foot,1e-4),c9.y);"
	                                      "float occ=0.0;"
	                                      "if(rpx>=1.0){"
	                                      "float j=frac(52.9829189*frac(dot(uv*c8.xy,float2(0.06711056,0.00583715))))*6.2831853;"
	                                      "int taps=(int)c9.w;float r2=c9.x*c9.x;"
	                                      "[loop]for(int i=0;i<taps;i++){"
	                                      "float a=((float)i+0.5)/(float)taps;"
	                                      "float t=j+a*43.9822972;"
	                                      "float2 s=uv+float2(cos(t),sin(t))*a*rpx*px;"
	                                      "if(any(s<0.0)||any(s>1.0))continue;"
	                                      "float3 v=pos_at(s)-p;float vv=dot(v,v);"
	                                      "occ+=max(0.0,dot(v,n)*rsqrt(vv+1e-4)-c12.z)*saturate(1.0-vv/r2);}"
	                                      "occ=saturate(occ/(float)taps*3.0*c12.x);}"
	                                      "if(c12.y>0.5)return float4((1.0-occ).xxx,cen.a);"
	                                      "return float4(lerp(cen.rgb,c11.rgb,occ*c11.a),cen.a);}";
	inline constexpr int k_ao_rows = 13;

	struct ao_settings_t {
		float m_radius    = 32.f;
		float m_max_px    = 80.f;
		float m_gun_range = 54.f;
		int m_taps        = 16;
		float m_color[ 4 ]{ 0.f, 0.f, 0.f, 1.f };
		float m_strength = 1.f;
		bool m_debug     = false;
		float m_bias     = 0.1f;
	};

	/* cs2 draws the world into a slice of the depth buffer ( viewport 0 .. 0.95, 3d skybox 0.95 .. 1 ): z row -> what the buffer holds.
	   without it every distance is bent, worse the farther. behind the slice = rebuilt w below 0 */
	inline void fold_depth_range( float view_proj[ 4 ][ 4 ], const float low, const float high )
	{
		for ( int c = 0; c < 4; ++c )
			view_proj[ 2 ][ c ] = view_proj[ 3 ][ c ] * low + view_proj[ 2 ][ c ] * ( high - low );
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

	inline bool ao_constants( const float view_proj[ 4 ][ 4 ], const float width, const float height, const float depth_width, const float depth_height,
	                          const ao_settings_t& set, float block[ k_ao_rows ][ 4 ] )
	{
		std::memset( block, 0, sizeof( float ) * 4 * k_ao_rows );
		float inverse[ 4 ][ 4 ];
		if ( !invert4( view_proj, inverse ) || !eye_from_view_proj( view_proj, block[ 10 ] ) )
			return false;
		std::memcpy( block[ 0 ], inverse, sizeof( inverse ) );
		block[ 8 ][ 0 ] = width;
		block[ 8 ][ 1 ] = height;
		block[ 8 ][ 2 ] = depth_width;
		block[ 8 ][ 3 ] = depth_height;
		block[ 9 ][ 0 ] = std::max( set.m_radius, 1.f );
		block[ 9 ][ 1 ] = std::max( set.m_max_px, 1.f );
		block[ 9 ][ 2 ] = std::max( set.m_gun_range, 0.f );
		block[ 9 ][ 3 ] = static_cast< float >( std::clamp( set.m_taps, 4, 64 ) );
		std::memcpy( block[ 11 ], set.m_color, sizeof( set.m_color ) );
		block[ 12 ][ 0 ] = std::max( set.m_strength, 0.f );
		block[ 12 ][ 1 ] = set.m_debug ? 1.f : 0.f;
		block[ 12 ][ 2 ] = set.m_bias;
		return true;
	}
}
