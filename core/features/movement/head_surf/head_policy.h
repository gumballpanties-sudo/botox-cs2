#pragma once
#include <algorithm>
#include <cmath>
namespace head_policy
{
// hold / catch gap = 7/256 - k*(1-n/64)*0.0195/64,
// cut n in {8,4,16}/64, k in {.5,.25,.75}. Live 12-06: holds at 0.0226 / 0.0258 kept, lost at 0.0278 / 0.0292.
constexpr double HOLD_CEIL=7./256.;
// nearer the face holds are full stops: the chain breaks
constexpr double GAP_FLOOR=.009;
// a hold needs the tick's fall over the top's height over the lip; after one the fall is 12..13/64: 1..4/64 chains, 5..6/64 often
constexpr double BAND_LOW=1./64.,BAND_HIGH=4./64.,BAND_EDGE=6./64.;
inline double hold_target(int i)
{
    static constexpr double cut[3]={8.,4.,16.},k[3]={.5,.25,.75};
    const int j=((i%9)+9)%9;
    return HOLD_CEIL-k[j%3]*(1.-cut[j/3]/64.)*.0195/64.;
}
// Lip approach without a catch: gap kept up to the ceiling, else aimed at hold_target(0). Live 12-07: catches at 0.0271 held
// 3 in a row, 0.0292 every other command, 0.0310 once (old keep 0.0285, aim 0.0276).
inline bool approach_keeps(double gap){return gap<=HOLD_CEIL;}
inline double approach_room(double gap){return gap-hold_target(0);}
// Lip catch score: a drop costs, an end inside the hold band (to 7/256) wins, past it loses to any in-band catch.
inline double lip_score(double dz,double gap)
{
    const double band=gap>.002&&gap<=HOLD_CEIL?3.:gap>HOLD_CEIL?-1.5:0.;
    return (std::max)(dz,0.)*-60.+(std::max)(-dz,0.)*-4.+2.+band;
}
// A tick cut at `at`/64: what its first piece falls. z moves on the 1/64 grid (sv_jump_precision_enable), the rounding's rest
// (m_flAccumulatedJumpError) goes on into the second piece. A catch keeps z, so the fall of the first piece is the height lost.
inline double cut_fall(double vz,double gravity,int at,double remainder,double* rest=nullptr)
{
    const double t=at/64./64.,raw=(vz-gravity*.5*t)*t+remainder,grid=std::nearbyint(raw*64.)/64.;
    if(rest)*rest=raw-grid;
    return -grid;
}
// The part of a command's fall after which the top passes the lip. Lab (nuke, real trace): a push with the travel catches 10 % of
// its approaches at 0.3, 6 % at 0.7, 0.2 % at 0.9; only a push against the travel still catches there, and that one brakes.
constexpr double PART_LOW=.15,PART_HIGH=.6,PART_BEST=.35;
inline double next_part(double inside,double vz,double half_fall)
{
    const double step=(half_fall-vz)/64.;
    return step>0?inside/step:9.;
}
inline bool holds_forward(double part){return part>=PART_LOW&&part<=PART_HIGH;}
inline bool prefer_rail(bool have,bool best_caught,bool best_missed,bool caught,bool missed)
{
    return !have || (caught && !best_caught) || (caught == best_caught && best_missed && !missed);
}
struct Contact
{
    bool valid{},finite_span{};
    double nx{},ny{},face{},height{},along_x{},along_y{},from{},to{};
};
// Necessary geometric conditions for keeping a known lip. This is not a
// replacement for a native catch: it only rejects an impossible continuation.
template<class V> inline bool reachable(const Contact& c,const V& origin,const V& velocity,bool ducked,double gravity)
{
    if(!c.valid)return true;
    if(!std::isfinite(origin.x)||!std::isfinite(origin.y)||!std::isfinite(origin.z)||
       !std::isfinite(velocity.x)||!std::isfinite(velocity.y)||!std::isfinite(velocity.z)||
       !std::isfinite(gravity)||gravity<=0)return false;
    const double gap=c.nx*origin.x+c.ny*origin.y-c.face;
    if(gap<-.004||gap>12.)return false;
    const double up=(std::max)(0.,double(velocity.z));
    const double highest=origin.z+(ducked?54.:72.)+up*up/(2.*gravity);
    if(highest<c.height-1./64.)return false;
    const double along=c.along_x*origin.x+c.along_y*origin.y;
    return !c.finite_span||(along>=c.from-1.&&along<=c.to+1.);
}
template<class V> inline bool recovery(const Contact& c,const V& origin,const V& velocity,bool ducked,
    const V& end,const V& end_velocity,bool end_ducked,double gravity)
{
    if(!reachable(c,origin,velocity,ducked,gravity)||!reachable(c,end,end_velocity,end_ducked,gravity))return false;
    if(!c.valid)return true;
    const double before=c.nx*origin.x+c.ny*origin.y-c.face,after=c.nx*end.x+c.ny*end.y-c.face;
    // Outside the catch window, the checked plan must actually approach it.
    return after<.03125||after<before-.0001;
}
// Preserve useful travel, not velocity into a wall. Up to half a unit/second
// (or 1%) is numerical slack, not permission for a full opposing air input.
inline bool progress(double before,double after)
{
    if(!std::isfinite(before)||!std::isfinite(after))return false;
    return after+(std::max)(.5,std::abs(before)*.01)>=(std::max)(0.,before);
}
// Travel preservation is separate from wall-normal clipping. A small numerical
// allowance is permitted; deliberately stopping along a wall is not recovery.
inline bool travel(double vx,double vy,double ax,double ay,double nx,double ny)
{
    const double n=std::hypot(nx,ny);
    if(!std::isfinite(n)||!std::isfinite(vx)||!std::isfinite(vy)||
       !std::isfinite(ax)||!std::isfinite(ay))return false;
    double tx{},ty{};
    if(n>.001){tx=-ny/n;ty=nx/n;}
    else{
        // A flat ceiling has no horizontal normal to remove. Preserve useful
        // travel along the actual root velocity rather than allowing a stop.
        const double speed=std::hypot(vx,vy);if(speed<5.)return true;
        tx=vx/speed;ty=vy/speed;
    }
    double before=vx*tx+vy*ty;
    if(before<0){tx=-tx;ty=-ty;before=-before;}
    return before<5.||progress(before,ax*tx+ay*ty);
}
inline bool safe(double vx,double vy,double ax,double ay,double nx,double ny,double minimum)
{
    const double speed=std::hypot(vx,vy);if(!std::isfinite(speed)||!std::isfinite(ax)||!std::isfinite(ay))return false;
    if(speed<=1.)return true;
    double tx=-ny,ty=nx;const double n=std::hypot(tx,ty);
    if(n>.001){tx/=n;ty/=n;if(vx*tx+vy*ty<0){tx=-tx;ty=-ty;}}
    else {tx=vx/speed;ty=vy/speed;}
    const double before=vx*tx+vy*ty,after=ax*tx+ay*ty;
    // Little along-edge motion: loss of the wall-normal component may be the catch.
    return before<5.||(after>=-.5&&after+.5>=before*minimum);
}
}
