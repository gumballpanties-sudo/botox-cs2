#pragma once
#include <algorithm>
#include <cmath>
namespace head_policy
{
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
