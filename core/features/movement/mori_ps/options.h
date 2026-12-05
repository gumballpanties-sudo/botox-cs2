#pragma once
#include "recovered/pixel_control.h"
namespace mori::movement::pixelsurf
{
struct Config
{
    recovered::PixelSettings planner;
    bool diagnostics=true,hit_point=false;
    bool operator==(const Config &other)const
    {return planner.cpp_backend==other.planner.cpp_backend&&planner.search_angle==other.planner.search_angle&&planner.search_steps==other.planner.search_steps&&
        planner.strafe_to_edge==other.planner.strafe_to_edge&&planner.always_strafe==other.planner.always_strafe&&planner.speed_boost==other.planner.speed_boost&&planner.only_edges_ahead==other.planner.only_edges_ahead&&
        planner.cpu_ms==other.planner.cpu_ms&&planner.intervals==other.planner.intervals&&diagnostics==other.diagnostics&&hit_point==other.hit_point;}
    template<class F> void Visit(F f){f("planner",planner);f("diagnostics",diagnostics);f("hit_point",hit_point);}
};
inline void normalize(Config &c)
{
    auto &s=c.planner;s.cpp_backend=false; // retired backend is never selectable
    s.search_angle=std::isfinite(s.search_angle)?std::clamp(s.search_angle,0.f,180.f):45.f;
    s.cpu_ms=std::isfinite(s.cpu_ms)?std::clamp(s.cpu_ms,.2f,8.f):4.f;
    s.search_steps=std::clamp(s.search_steps,1,128);s.intervals=std::clamp(s.intervals,64,4096);
}
}
