#pragma once
#include <chrono>
#include <cstdint>
#include <algorithm>
namespace mori::movement::pixelsurf::recovered
{
struct PlanProfile
{
    bool enabled{};
    unsigned continuations{},full_searches{},models{};
    std::uint64_t allocations{},frees{},peak_bytes{};
    double continuation_ms{},geometry_ms{},preparation_ms{},solve_ms{},synthesis_ms{},retain_ms{},replay_check_ms{};
};
struct ProfileScope
{
    using Clock=std::chrono::steady_clock;
    double *value{};Clock::time_point start{};
    ProfileScope(bool enabled,double &target):value(enabled?&target:nullptr){if(value)start=Clock::now();}
    ~ProfileScope(){if(value)*value+=std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
};
inline void add_profile(PlanProfile &a,const PlanProfile &b)
{
    a.enabled|=b.enabled;a.continuations+=b.continuations;a.full_searches+=b.full_searches;a.models+=b.models;
    a.allocations+=b.allocations;a.frees+=b.frees;a.peak_bytes=(std::max)(a.peak_bytes,b.peak_bytes);
    a.continuation_ms+=b.continuation_ms;a.geometry_ms+=b.geometry_ms;a.preparation_ms+=b.preparation_ms;
    a.solve_ms+=b.solve_ms;a.synthesis_ms+=b.synthesis_ms;a.retain_ms+=b.retain_ms;a.replay_check_ms+=b.replay_check_ms;
}
}
