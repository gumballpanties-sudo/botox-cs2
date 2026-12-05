#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mori::movement::solace_port::head_wallbug
{
struct Input
{
    float yaw{},left{},turn{},cut{};
    bool press{},release{},duck_held{};
};
struct Frame
{
    std::array<float,3> origin{},velocity{},mins{},maxs{};
    float duck{};
    int jump{};
    bool valid{},ground{};
};
struct Path
{
    std::array<Input,5> inputs{};
    std::array<Frame,5> frames{};
    std::array<bool,5> supported{},contact{},clear{};
    unsigned count{};
    bool acquisition_only{};
};
struct ContactCheck
{
    bool floor_query{},contact_query{},floor_start{},contact_start{},clear{},contact{};
    float floor_fraction=1,contact_fraction=1,floor_normal_z{},normal_alignment{};
};
struct Rejection
{
    unsigned mask{},tick{};
    Frame before,after;
    ContactCheck geometry;
};
struct Geometry
{
    unsigned walls{},lips{},version{},scan_step{};
    bool ground_anchor{};
};
struct Work
{
    bool requested{},proposed{},verified{},owns{},forecast_stopped{},confirmed{},fault{},limited{},prefix{},catch_only{},acquisition_limited{};
    unsigned trials{},steps{},traces{},supported_trials{},rejected{},held{};
    float first_speed{},terminal_speed{},pressure{},duck{};
    std::array<float,3> root{},velocity{},first_origin{},first_velocity{},end_origin{},end_velocity{},normal{};
    Input selected;
    unsigned path_count{};int jump{};
    double milliseconds{},allowance{};
    unsigned probes{},probe_failures{},probe_hits{},planes{},usable_planes{},rail_sides{};
    Geometry geometry;
    bool source_holding{},source_contact{};
    Rejection rejection;
    unsigned unsupported_steps{},uncontacted_steps{};
    const char* acquisition_reason="HeadSurf acquisition not searched";
    const char* rail_reason="HeadSurf rail not searched";
    const char* reason="HeadSurf Wallbug not searched";
};
inline float speed(const Frame& frame){return std::hypot(frame.velocity[0],frame.velocity[1]);}
inline bool finite(const Frame& frame)
{
    if(!frame.valid||!std::isfinite(frame.duck))return false;
    for(unsigned axis=0;axis<3;++axis)
        if(!std::isfinite(frame.origin[axis])||!std::isfinite(frame.velocity[axis])||
           !std::isfinite(frame.mins[axis])||!std::isfinite(frame.maxs[axis])||frame.mins[axis]>=frame.maxs[axis])return false;
    return true;
}
inline bool vertical_support(const Frame& before,const Frame& after,float gravity)
{
    if(!finite(before)||!finite(after)||!std::isfinite(gravity)||gravity<=0||before.velocity[2]>0||after.velocity[2]>0)return false;
    const double free_z=before.origin[2]+before.velocity[2]/64.-.5*gravity/(64.*64.);
    const double free_vz=before.velocity[2]-gravity/64.;
    const double spacing=std::fabs(double(std::nextafter(before.origin[2],INFINITY))-before.origin[2]);
    return after.velocity[2]-free_vz>gravity/512.&&after.origin[2]-free_z>=-(std::max)(.0001,spacing*4);
}
inline bool same(const Frame& a,const Frame& b)
{
    return finite(a)&&finite(b)&&a.origin==b.origin&&a.velocity==b.velocity&&a.mins==b.mins&&a.maxs==b.maxs&&
        a.duck==b.duck&&a.jump==b.jump&&a.ground==b.ground;
}
inline bool stationary(const Path& path)
{
    if(path.count<3||path.count>path.frames.size())return false;
    const auto& anchor=path.frames[path.count-3];
    for(unsigned i=path.count-3;i<path.count;++i) {
        const auto& frame=path.frames[i];
        if(!finite(frame)||frame.ground||!path.supported[i]||!path.contact[i]||!path.clear[i]||speed(frame)>.1f||
           std::fabs(double(frame.origin[2])-anchor.origin[2])>.001||
           std::hypot(double(frame.origin[0])-anchor.origin[0],double(frame.origin[1])-anchor.origin[1])>.01)return false;
    }
    return true;
}
inline bool supported(const Path& path,int jump)
{
    if(path.count<3||path.count>path.frames.size())return false;
    unsigned held=0;
    for(unsigned i=0;i<path.count;++i) {
        if(!finite(path.frames[i])||path.frames[i].ground||path.frames[i].jump!=jump||!path.clear[i])return false;
        if(path.supported[i]&&path.contact[i])++held;
        else if(held)return false;
    }
    return held>=3;
}
inline bool acquired_contact(const Path& path,int jump,unsigned prefix)
{
    if(path.count!=prefix||!prefix||prefix>2)return false;
    for(unsigned i=0;i<path.count;++i)
        if(!finite(path.frames[i])||path.frames[i].ground||path.frames[i].jump!=jump||!path.clear[i])return false;
    return path.supported[prefix-1]&&path.contact[prefix-1];
}
inline double travel(const Path& path,const Frame& root)
{
    auto prior=root.origin;double distance=0;
    for(unsigned i=0;i<path.count;++i) {
        const auto& at=path.frames[i].origin;
        distance+=std::hypot(double(at[0])-prior[0],double(at[1])-prior[1]);prior=at;
    }
    return distance;
}
class Controller
{
public:
    void reset(){*this={};}
    bool warm(unsigned actor,unsigned command,const Frame& root)const
    {return owner_==actor&&command_+1==command&&route_.count>=2&&same(root,route_.frames[0]);}
    const Path& route()const{return route_;}
    template<class Acquire,class Evaluate> bool run(unsigned actor,unsigned command,const Frame& root,Work& work,Acquire&& acquire,Evaluate&& evaluate)
    {
        work.requested=true;
        if(!finite(root)||root.ground){reset();work.reason="HeadSurf Wallbug requires a finite airborne root";return false;}
        if(last_actor_==actor&&last_seen_==command) {
            owner_=before_.owner;command_=before_.command;route_=before_.route;station_=before_.station;held_=before_.held;
        } else {
            if(owner_!=actor||(command!=command_&&command!=command_+1))reset();
            before_={route_,station_,held_,owner_,command_};
        }
        last_actor_=actor;last_seen_=command;
        if(warm(actor,command,root)&&route_.supported[0]&&route_.contact[0]&&speed(root)<=.1f) {
            if(held_&&std::fabs(double(root.origin[2])-station_.origin[2])<=.001&&
               std::hypot(double(root.origin[0])-station_.origin[0],double(root.origin[1])-station_.origin[1])<=.01)++held_;
            else {held_=1;station_=root;}
        } else held_=0;
        const bool reuse=warm(actor,command,root);
        const auto retained=route_;
        owner_=actor;command_=command;
        work.held=held_;work.confirmed=held_>=3;
        Path best,catch_route;
        auto consider=[&](const Input& input,unsigned prefix,float pressure) {
            Path candidate;
            if(!evaluate(input,prefix,pressure,candidate)){++work.rejected;return;}
            if(!supported(candidate,root.jump)){++work.rejected;return;}
            ++work.supported_trials;
            const auto terminal=speed(candidate.frames[candidate.count-1]);
            if(terminal>.1f&&terminal+.000001f>=speed(root))return;
            const bool stopped=stationary(candidate);
            const bool prior_stopped=best.count&&stationary(best);
            if(!best.count||(stopped&&!prior_stopped)||(stopped==prior_stopped&&
                (terminal+.000001f<speed(best.frames[best.count-1])||
                 (std::fabs(terminal-speed(best.frames[best.count-1]))<=.000001f&&travel(candidate,root)<travel(best,root))))) {
                best=candidate;work.prefix=prefix!=0;work.pressure=pressure;
            }
        };
        if(reuse)for(float pressure:{0.f,.5f,1.f,.1f})consider(retained.inputs[1],1,pressure);
        if(!best.count) {
            Input source;
            if(acquire(source)) {
                work.proposed=true;
                const unsigned prefix=source.press?2:1;
                catch_route.acquisition_only=true;
                if(!evaluate(source,prefix,0.f,catch_route)||!acquired_contact(catch_route,root.jump,prefix))catch_route={};
                for(float pressure:{0.f,.5f,1.f,.1f,.01f})consider(source,prefix,pressure);
                for(float pressure:{0.f,.5f,1.f})consider(source,0,pressure);
            }
        }
        if(!best.count&&catch_route.count){best=catch_route;work.catch_only=work.prefix=true;work.pressure=0;}
        if(!best.count){route_={};held_=0;work.confirmed=false;work.reason=work.proposed?
            "HeadSurf command proposed; no supported braking continuation":work.acquisition_reason;return false;}
        route_=best;work.owns=work.verified=true;work.forecast_stopped=stationary(best);
        work.path_count=best.count;work.selected=best.inputs[0];
        work.first_origin=best.frames[0].origin;work.first_velocity=best.frames[0].velocity;
        work.end_origin=best.frames[best.count-1].origin;work.end_velocity=best.frames[best.count-1].velocity;
        work.first_speed=speed(best.frames[0]);work.terminal_speed=speed(best.frames[best.count-1]);
        work.reason=work.catch_only?"Native HeadSurf catch retained; braking will replan from its real root":work.confirmed?"HeadSurf Wallbug observed stationary":work.forecast_stopped?
            "HeadSurf Wallbug stationary route verified; observing real roots":"HeadSurf contact retained while braking";
        return true;
    }
private:
    unsigned owner_{},command_{},held_{},last_actor_{},last_seen_{};
    Path route_{};
    Frame station_{};
    struct Before {Path route;Frame station;unsigned held{},owner{},command{};}before_{};
};
}
