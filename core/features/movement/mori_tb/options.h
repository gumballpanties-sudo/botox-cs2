#pragma once
#include <algorithm>
#include <cmath>
#include <array>
#include <string>
namespace mori::movement::source_move
{
struct Config
{
    bool silent=false, acceleration=false, hit_notification=false, diagnostics=false;
    bool hit_point=false;
    float cpu_ms=3.f, target_gap=.03125f;
    int steps=320, horizon=32, catch_ticks=4, hold_ticks=12;
    int discovery_traces=160, extended_traces=112;
    bool operator==(const Config &)const=default;
    template<class F> void Visit(F f)
    {
        f("silent",silent);f("acceleration",acceleration);f("hit_notification",hit_notification);f("diagnostics",diagnostics);
        f("hit_point",hit_point);f("cpu_ms",cpu_ms);f("target_gap",target_gap);f("steps",steps);f("horizon",horizon);
        f("catch_ticks",catch_ticks);f("hold_ticks",hold_ticks);f("discovery_traces",discovery_traces);f("extended_traces",extended_traces);
    }
};
inline void normalize(Config &c)
{
    c.cpu_ms=std::isfinite(c.cpu_ms)?std::clamp(c.cpu_ms,.2f,6.f):3.f;
    c.target_gap=std::isfinite(c.target_gap)?std::clamp(c.target_gap,-.01f,.08f):.03125f;
    c.steps=std::clamp(c.steps,16,2048);c.horizon=std::clamp(c.horizon,8,128);
    c.catch_ticks=std::clamp(c.catch_ticks,2,(std::min)(16,c.horizon));
    c.hold_ticks=std::clamp(c.hold_ticks,c.catch_ticks,(std::min)(32,c.horizon));
    c.discovery_traces=std::clamp(c.discovery_traces,32,512);c.extended_traces=std::clamp(c.extended_traces,0,256);
}
struct TrialSummary
{
    float yaw{},forward{},side{};
    int phases{},requested{},steps{},classification{},catches{},first_near{},first_catch{};
    float end[3]{},velocity[3]{};unsigned flags{};
    const char *stop="Not run";
};
struct Diagnostics
{
    const char *reason="Idle";
    bool owns{},caught{},locked{},solved{},fault{},extended{},interval{};
    unsigned sequence{};
    int traces{},branches{},steps{},phases{};
    float push{},gap{},interval_low{},interval_high{},normal_x{},normal_y{},top{};
    double milliseconds{},worst_ms{};
    double published_at{};
    bool edge_found{},predicted_landing{},predicted_catch{},budget_limited{};
    float wall[3]{},landing[3]{};
    int samples{},off{},over{},partial{},horizon_ends{},grounded_ends{},released_ends{};
    float last_z{},last_vz{};unsigned last_flags{};
    float input_yaw{},input_forward{},input_side{};
    bool hit_input_valid{};unsigned hit_command{};
    float hit_yaw{},hit_forward{},hit_side{};int hit_phases{};
    bool retained{};
    int candidate_rejections{};
    unsigned provider_steps{},provider_reused_steps{},provider_rewinds{},provider_checkpoints{};
    std::size_t provider_snapshot_bytes{};
    double provider_session_ms{},provider_rollback_ms{};
    std::string native_message,native_details;
    Config settings;
    float root[3]{},root_velocity[3]{};
    std::array<TrialSummary,64> trials{};int trial_count{},omitted_trials{};
};
}
