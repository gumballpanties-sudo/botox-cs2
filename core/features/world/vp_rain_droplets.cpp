#include "vp_rain.h"
#include "world_internal.h"
#include "../screen/fx.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>

/* amphs lens rain v2 ( postfx_ps_rain.hlsl + postfx.cpp on_frame_stage / set_rain_cb ) on n_fx at the hud point: never on the hud */
namespace
{
	const std::string k_shader = R"(
#define resolution c0.xy
#define time c0.z
#define intensity c0.w
#define density c1.x
#define flow c1.y
#define droplet_size c1.z
#define fog c1.w
#define drift c2.x
#define smear c2.y
#define rush c2.z
#define jolt c2.w
static const float TAU = 6.2831853;
float hash21(float2 p){float3 p3=frac(float3(p.xyx)*0.1031);p3+=dot(p3,p3.yzx+33.33);return frac((p3.x+p3.y)*p3.z);}
float3 hash32(float2 p){float3 p3=frac(float3(p.xyx)*float3(0.1031,0.1030,0.0973));p3+=dot(p3,p3.yxz+33.33);return frac((p3.xxy+p3.yzz)*p3.zyx);}
float value_noise(float2 p){
    const float2 i=floor(p);float2 f=frac(p);f=f*f*(3.0-2.0*f);
    return lerp(lerp(hash21(i),hash21(i+float2(1,0)),f.x),lerp(hash21(i+float2(0,1)),hash21(i+float2(1,1)),f.x),f.y);}
struct water{float h;float2 q;float r;float wet;float edge;};
void add_drop(inout water w,float2 d,float radius,float squash){
    float2 q=d/max(radius,1e-5);q.y*=squash;q.x/=1.0+0.18*saturate(q.y);
    const float h=1.0-dot(q,q);
    if(h>w.h){w.h=h;w.q=q;w.r=radius;w.edge=(1.0-length(q))*radius;}}
void condensation(inout water w,float2 p,float cells,float seed,float chance,float max_r){
    const float2 g=p*cells;const float2 id=floor(g);const float2 f=frac(g);
    const float3 a=hash32(id+seed*19.17);
    const float rate=0.035+a.x*0.06;const float t=time*rate+a.y;const float cycle=floor(t);const float phase=t-cycle;
    const float3 b=hash32(id+cycle*7.31+seed*3.7);
    if(b.z>chance)return;
    const float grow=smoothstep(0.0,0.12,phase)*(1.0-smoothstep(0.55,1.0,phase));
    const float radius_cells=max_r*lerp(0.35,1.0,b.x*b.x)*grow;
    if(radius_cells<=0.002)return;
    const float2 c=max_r+frac(b.xy+a.z)*(1.0-2.0*max_r);
    const float wobble=1.0+0.3*jolt*sin(time*40.0+a.x*TAU);
    add_drop(w,(f-c)/cells,radius_cells/cells,wobble);}
float path_x(float y,float3 r){return 0.5+(r.x-0.5)*0.2+0.07*sin(y*TAU*1.3+r.y*TAU)+0.025*sin(y*TAU*3.7+r.z*TAU);}
void sliding(inout water w,float2 p,float cell_w,float aspect_cells,float seed,float chance,float rate_scale,float inertia){
    p.x-=drift*inertia;
    const float cell_h=cell_w*aspect_cells;
    float2 g=p/float2(cell_w,cell_h);
    const float column=floor(g.x);
    g.y+=hash21(float2(column,seed*11.3));
    const float2 id=floor(g);const float2 f=frac(g);
    const float3 a=hash32(id+seed*5.23);
    const float rate=(0.22+0.4*a.x)*rate_scale;const float t=flow*rate+a.y;const float cycle=floor(t);const float phase=t-cycle;
    const float3 r=hash32(id+cycle*13.7+seed*2.9);
    if(r.z>chance)return;
    const float k=3.0+floor(a.z*3.0);
    const float slide=phase-0.92*sin(TAU*k*phase)/(TAU*k);
    const float drop_y=lerp(0.08,0.92,slide);
    const float vis=smoothstep(0.0,0.06,phase)*(1.0-smoothstep(0.88,1.0,phase));
    const float radius=cell_w*lerp(0.13,0.2,r.x)*vis;
    const float2 c=float2(path_x(drop_y,r),drop_y);
    float2 d=(f-c)*float2(cell_w,cell_h);
    const float lateral=smear*inertia;
    if(d.x*lateral<0.0)d.x/=1.0+0.25*saturate(abs(lateral));
    if(d.y<0.0)d.y/=1.0+0.6*rush;
    const float wobble=1.0+0.22*jolt*sin(time*45.0+r.y*TAU);
    add_drop(w,d,radius,0.88*wobble);
    const float trail_len=0.55+0.25*rush;
    const float behind=drop_y-f.y;
    if(behind>0.0&&behind<trail_len){
        const float along=1.0-behind/trail_len;
        const float dx=(f.x-path_x(f.y,r))*cell_w;
        const float width=radius*lerp(0.22,0.68,along);
        const float film=(1.0-smoothstep(width*0.45,width,abs(dx)))*smoothstep(0.0,0.45,along);
        w.wet=max(w.wet,film*vis);
        const float seg=cell_w*0.34/cell_h;
        const float sid=floor(f.y/seg);
        const float3 s=hash32(float2(sid,id.x*3.1+id.y*17.0+cycle*1.37+seed));
        const float by=(sid+0.5)*seg;
        const float bead_behind=drop_y-by;
        if(s.x<0.6&&bead_behind>radius/cell_h*1.6&&bead_behind<trail_len){
            const float bead_along=1.0-bead_behind/trail_len;
            const float br=radius*lerp(0.12,0.3,s.y*s.y)*smoothstep(0.0,0.3,bead_along);
            const float bx=path_x(by,r)+(s.z-0.5)*width/cell_w;
            add_drop(w,(f-float2(bx,by))*float2(cell_w,cell_h),br,1.0);}}}
float3 sample_scene(float2 uv){return s0.SampleLevel(fx_linear,saturate(uv),0).rgb;}
float3 frosted(float2 uv,float radius_px){
    static const float2 k_disk[12]={
        float2(-0.326,-0.406),float2(-0.840,-0.074),float2(-0.696,0.457),float2(-0.203,0.621),
        float2(0.962,-0.195),float2(0.473,-0.480),float2(0.519,0.767),float2(0.185,-0.893),
        float2(0.507,0.064),float2(0.896,0.412),float2(-0.322,-0.933),float2(-0.792,-0.598)};
    const float angle=hash21(uv*resolution)*TAU;
    const float2 cs=float2(cos(angle),sin(angle));
    const float2 scale=radius_px/max(resolution,1.0);
    float3 sum=sample_scene(uv);
    [unroll]for(int i=0;i<12;++i){const float2 o=k_disk[i];const float2 ro=float2(o.x*cs.x-o.y*cs.y,o.x*cs.y+o.y*cs.x);sum+=sample_scene(uv+ro*scale);}
    return sum/13.0;}
float4 main(float2 uv:TEXCOORD0):COLOR0{
    const float aspect=resolution.x/max(resolution.y,1.0);
    const float2 p=float2(uv.x*aspect,uv.y);
    const float size=max(droplet_size,0.25);
    const float dens=saturate(density/3.0);
    water w;w.h=0.0;w.q=float2(0.0,0.0);w.r=0.0;w.wet=0.0;w.edge=0.0;
    condensation(w,p,46.0/size,1.0,lerp(0.25,0.95,dens),0.3);
    condensation(w,p+float2(0.37,0.11),19.0/size,2.0,lerp(0.05,0.35,dens),0.32);
    sliding(w,p,0.15*size,4.0,3.0,lerp(0.3,0.9,dens),1.0,1.0);
    sliding(w,p+float2(0.051,0.27),0.21*size,3.5,4.0,lerp(0.15,0.6,dens),0.75,1.3);
    sliding(w,p+float2(0.093,0.53),0.1*size,5.0,5.0,lerp(0.2,0.7,dens),1.3,0.7);
    const float strength=saturate(intensity);
    const float extra=max(intensity-1.0,0.0);
    const float drop=w.h>0.0?saturate(w.edge*resolution.y/1.2):0.0;
    float3 base=sample_scene(uv);
    const float clear=max(drop,w.wet);
    if(fog>0.001){
        const float patch=value_noise(p*3.5+float2(0.0,time*0.004))*0.6+value_noise(p*9.0-time*0.006)*0.4;
        const float2 c=uv-0.5;
        const float edge=saturate(dot(c,c)*2.2);
        const float amount=saturate(fog*(0.55+0.6*patch+0.45*edge))*(1.0-clear);
        if(amount>0.001){
            const float3 blurred=frosted(uv,7.0*resolution.y/1080.0);
            const float3 milky=lerp(blurred,dot(blurred,float3(0.299,0.587,0.114)).xxx,0.25)*1.04+0.025;
            base=lerp(base,milky,amount);}}
    if(w.wet>0.001&&drop<0.999){
        const float wobble=(value_noise(p*60.0)-0.5)*0.0025*w.wet;
        base=lerp(base,sample_scene(uv+float2(wobble,0.0)),w.wet*0.85)*(1.0-0.04*w.wet);}
    float3 color=base;
    if(drop>0.001){
        const float2 offset=-w.q*w.r*2.6;
        const float2 ruv=uv+float2(offset.x/aspect,offset.y);
        float3 inside=sample_scene(ruv);
        const float3 n=normalize(float3(w.q*1.35,max(w.h,0.05)+0.35));
        const float rim=smoothstep(0.0,0.55,w.h);
        inside*=lerp(0.55,1.0,rim*rim*(3.0-2.0*rim));
        const float caustic=pow(saturate(dot(n,normalize(float3(-0.25,0.75,0.6)))),6.0)*(1.0-rim*0.5);
        inside+=caustic*(0.08+0.06*extra)*(0.6+inside);
        const float3 hv=normalize(float3(-0.45,-0.6,0.66)+float3(0.0,0.0,1.0));
        const float spec=pow(saturate(dot(n,hv)),90.0)*0.9+pow(saturate(dot(n,normalize(float3(0.35,-0.2,1.0)))),40.0)*0.12;
        inside+=spec*(0.75+0.5*extra);
        color=lerp(base,inside,drop);}
    color=lerp(sample_scene(uv),color,strength);
    return float4(saturate(color),s0.SampleLevel(fx_linear,uv,0).a);}
)";

	float parameter( const float value, const float fallback, const float low, const float high )
	{
		return std::isfinite( value ) ? std::clamp( value, low, high ) : fallback;
	}

	/* game thread writes ( droplets_react ), render thread reads */
	std::atomic< float > g_react_rush{ 0.f }, g_react_swing{ 0.f }, g_react_jolt{ 0.f };
	/* droplets off: the next draw starts from zero ( amphs !want_rain reset ) */
	std::atomic< bool > g_restart{ false };

	/* game thread */
	struct react_t {
		std::chrono::steady_clock::time_point m_last{ };
		bool m_has_last = false, m_was_ground = true;
		float m_yaw = 0.f, m_pitch = 0.f, m_fall_peak = 0.f;
	} g_react{ };

	/* render thread */
	n_fx::target_t g_source{ }, g_out{ };
	std::chrono::steady_clock::time_point g_last_frame{ };
	float g_time = 0.f, g_flow = 0.f, g_drift = 0.f, g_smear = 0.f, g_rush = 0.f, g_jolt = 0.f;
	bool g_logged = false;

	void idle( )
	{
		g_react_rush  = 0.f;
		g_react_swing = 0.f;
		g_react.m_has_last   = false;
		g_react.m_was_ground = true;
		g_react.m_fall_peak  = 0.f;
	}
}

void n_vp_rain::droplets_preload( ) { n_fx::prefetch( k_shader ); }

bool n_vp_rain::droplets_wanted( )
{
	return GET_VARIABLE( g_variables.m_vp_rain_droplets, bool ) && parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_intensity, float ), 0.f, 0.f, 2.f ) > 0.f;
}

/* amphs postfx::on_frame_stage */
void n_vp_rain::droplets_react( )
{
	if ( !droplets_wanted( ) )
		g_restart = true;
	C_CSPlayerPawn* const pawn = n_world::local_pawn( );
	const Vector3D* view       = Interfaces::pCSGOInput ? Interfaces::pCSGOInput->GetViewAngles( ) : nullptr;
	if ( !GET_VARIABLE( g_variables.m_vp_rain_droplets, bool ) || !( GET_VARIABLE( g_variables.m_vp_rain_droplets_react, float ) > 0.f ) || !pawn || !view ) {
		idle( );
		return;
	}
	const Vector3D velocity = pawn->GetAbsVelocity( );
	const int flags         = pawn->GetFlags( );
	const float yaw = view->y, pitch = view->x;
	if ( !std::isfinite( velocity.z ) || !std::isfinite( yaw ) || !std::isfinite( pitch ) ) {
		idle( );
		return;
	}

	const auto now          = std::chrono::steady_clock::now( );
	const float dt          = std::chrono::duration< float >( now - g_react.m_last ).count( );
	const bool had_last     = g_react.m_has_last;
	const float last_yaw    = g_react.m_yaw;
	const float last_pitch  = g_react.m_pitch;
	g_react.m_last          = now;
	g_react.m_yaw           = yaw;
	g_react.m_pitch         = pitch;
	g_react.m_has_last      = true;
	if ( !had_last || dt < 0.001f || dt > 0.25f )
		return;

	const float yaw_rate   = std::remainder( yaw - last_yaw, 360.f ) / dt;
	const float pitch_rate = std::remainder( pitch - last_pitch, 360.f ) / dt;
	const auto past        = []( const float rate, const float stick, const float full ) {
		const float over = ( std::max )( std::fabs( rate ) - stick, 0.f ) / full;
		return std::copysign( ( std::min )( over, 1.5f ), rate );
	};
	const float swing = past( yaw_rate, 140.f, 450.f );
	const float tilt  = past( pitch_rate, 100.f, 350.f );

	const bool on_ground = ( flags & FL_ONGROUND ) != 0;
	float rush           = 0.f;
	if ( !on_ground ) {
		rush += 0.9f + ( std::min )( std::fabs( velocity.z ) / 320.f, 1.6f );
		g_react.m_fall_peak = ( std::max )( g_react.m_fall_peak, -velocity.z );
	} else if ( !g_react.m_was_ground ) {
		const float impact = std::clamp( g_react.m_fall_peak / 550.f, 0.25f, 1.f );
		if ( impact > g_react_jolt.load( std::memory_order_relaxed ) )
			g_react_jolt.store( impact, std::memory_order_relaxed );
		g_react.m_fall_peak = 0.f;
	}
	g_react.m_was_ground = on_ground;
	rush += -tilt * ( tilt < 0.f ? 1.4f : 0.7f );
	rush += std::fabs( swing ) * 0.6f;

	g_react_rush.store( std::clamp( rush, -0.9f, 4.f ), std::memory_order_relaxed );
	g_react_swing.store( swing, std::memory_order_relaxed );
}

/* amphs postfx present: time / flow integration + set_rain_cb */
bool n_vp_rain::droplets_run( n_fx::frame_t& frame )
{
	const auto now      = std::chrono::steady_clock::now( );
	const float elapsed = std::chrono::duration< float >( now - g_last_frame ).count( );
	g_last_frame        = now;
	if ( g_restart.exchange( false ) )
		g_time = g_flow = g_drift = g_smear = g_rush = g_jolt = 0.f;
	if ( elapsed > 0.f && elapsed < 0.25f ) {
		g_time += elapsed;
		const float react   = parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_react, float ), 1.f, 0.f, 2.f );
		const auto approach = [ elapsed ]( float& value, const float target, const float up, const float down ) {
			const float rate = std::fabs( target ) > std::fabs( value ) ? up : down;
			value += ( target - value ) * ( 1.f - std::exp( -elapsed * rate ) );
		};
		approach( g_rush, g_react_rush.load( std::memory_order_relaxed ) * react, 7.f, 2.2f );
		approach( g_smear, g_react_swing.load( std::memory_order_relaxed ) * react, 12.f, 3.f );
		const float impact = g_react_jolt.exchange( 0.f, std::memory_order_relaxed ) * react;
		g_jolt             = ( std::max )( g_jolt, ( std::min )( impact, 1.f ) ) * std::exp( -elapsed * 3.2f );
		const float base   = parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_speed, float ), 0.35f, 0.f, 2.f );
		const float boost  = g_rush + 3.f * g_jolt;
		const float speed  = base * ( std::max )( 1.f + boost, 0.08f ) + 0.18f * ( std::max )( boost, 0.f );
		g_flow += elapsed * speed;
		g_drift += elapsed * g_smear * 0.3f;
		if ( std::fabs( g_drift ) > 4000.f )
			g_drift = 0.f;
	}

	const float intensity = parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_intensity, float ), 0.f, 0.f, 2.f );
	if ( intensity <= 0.f )
		return false;
	ID3D11PixelShader* const shader = n_fx::pixel_shader( k_shader );
	if ( !shader )
		return false;
	ID3D11ShaderResourceView* const input = n_fx::grab( frame.m_context, frame.m_back, g_source );
	if ( !input || !g_out.ensure( frame.m_device, frame.m_width, frame.m_height, g_source.m_format ) )
		return false;

	const float constants[ 3 ][ 4 ] = {
		{ static_cast< float >( frame.m_width ), static_cast< float >( frame.m_height ), g_time, intensity },
		{ parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_density, float ), 1.f, 0.25f, 3.f ), g_flow,
		  parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_size, float ), 1.f, 0.25f, 2.f ), parameter( GET_VARIABLE( g_variables.m_vp_rain_droplets_fog, float ), 0.35f, 0.f, 1.f ) },
		{ g_drift, std::clamp( g_smear, -1.5f, 1.5f ), std::clamp( g_rush * 0.5f, 0.f, 1.f ), std::clamp( g_jolt, 0.f, 1.f ) } };
	n_fx::draw( shader, g_out.m_rtv, frame.m_width, frame.m_height, { input }, constants[ 0 ], 3 );
	frame.m_context->CopyResource( frame.m_back, g_out.m_texture );
	if ( !g_logged ) {
		g_logged = true;
		MESSAGE_INFO( "[vp_rain] droplets: first draw %ux%u", frame.m_width, frame.m_height );
	}
	return true;
}

void n_vp_rain::droplets_release( )
{
	g_source.release( );
	g_out.release( );
	g_time = g_flow = g_drift = g_smear = g_rush = g_jolt = 0.f;
}
