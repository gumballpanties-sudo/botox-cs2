#pragma once
#include <algorithm>
#include <cmath>

// Leg / head surf candidate: one tick cut at n/64 into two wish angles.
// Angles in degrees from the travel direction along the wall, + toward the wall. Speeds u/s, + into the wall.
namespace movement::texturebug::cut_seed
{
inline constexpr double SKIN=.02734375,END_INTO=.0195;
inline constexpr int CUTS[3]={8,4,16};
inline constexpr double DEPTHS[3]={.5,.25,.75};
struct Frame {double along{},into{},cap{},accel{},gap{};}; // accel = wish speed * airaccelerate * friction / 64
struct Seed {bool ok{};double first{},second{},cut_gap{},end_gap{};};

inline double target(int cut,double depth) {return SKIN-depth*(1.-cut*.015625)*END_INTO*.015625;}

inline void gain(double add,double span,double& now,double& late)
{
    now=late=0;
    if(!(add>0))return;
    const double half=span*.5;
    if(half<=add){now=half;late=add<span?add-half:half;}
    else now=add;
}

inline double travel(const Frame& f,double first,double when,double end_into,Seed& out)
{
    constexpr double rad=3.141592653589793/180.,tick=.015625;
    const double t1=when,t2=1.-when;
    const double c=std::cos(first*rad),s=std::sin(first*rad);
    double now,late;
    gain(f.cap-(c*f.along+s*f.into),t1*f.accel,now,late);
    const double moved=f.into*t1*tick+s*t1*tick*now;
    const double along=f.along+c*(now+late),into=f.into+s*(now+late);
    const double need=end_into-into;
    const auto reach=[&](double angle) {
        const double c2=std::cos(angle*rad),s2=std::sin(angle*rad);
        double n2,l2;gain(f.cap-(c2*along+s2*into),t2*f.accel,n2,l2);
        return s2*(n2+l2);
    };
    const double low=reach(-90.);
    double second=need<low?-90.:90.;
    if(low<=need&&need<=reach(90.))
    {
        double lo=-90.,hi=90.;
        for(int i=0;i<24;++i)
        {
            const double mid=.5*(hi+lo),got=reach(mid);
            if(need<=got)hi=mid;
            if(got<need)lo=mid;
        }
        second=hi;
    }
    out.second=second;out.cut_gap=f.gap-moved;
    const double c2=std::cos(second*rad),s2=std::sin(second*rad),add=f.cap-(c2*along+s2*into);
    return t2*into*tick+moved+(add>0?s2*t2*tick*(std::min)(add,t2*f.accel*.5):0.);
}

inline Seed solve(const Frame& f,int cut,double gap_target,double end_into=END_INTO)
{
    Seed out;
    const double when=cut*.015625,want=f.gap-gap_target;
    const auto run=[&](double angle){return travel(f,angle,when,end_into,out);};
    double first;
    if(run(-90.)<=want&&want<=run(90.))
    {
        double lo=-90.,hi=90.,probe=0.,got=run(0.);
        for(int i=0;i<23;++i)
        {
            if(want<=got)hi=probe;
            if(got<want)lo=probe;
            probe=.5*(lo+hi);got=run(probe);
        }
        first=got<want?hi:probe;out.ok=true;
    }
    else first=want<run(-90.)?-90.:90.;
    out.first=first;out.end_gap=f.gap-run(first);
    return out;
}

// hold: back to the catch gap (anchor) when one tick reaches it (cut 4 pulls ~0.0017, 8 ~0.006, 16 ~0.02), else halfway,
// else the gap it starts from; the last piece always moves toward the wall
inline Seed hold(const Frame& f,int cut,double anchor)
{
    const double low=(std::min)(f.gap,anchor);
    double last=-1.;
    for(double goal:{low,.5*(low+f.gap),f.gap}) {
        if(goal==last)continue;
        last=goal;
        const Seed out=solve(f,cut,goal);
        if(out.ok&&out.cut_gap>goal)return out;
    }
    return {};
}
}
