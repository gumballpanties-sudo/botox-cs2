#pragma once
#include "tb_host.h"
#include "head_wallbug.h"
#include "yaw_diagnostics.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mori::movement::texturebug
{
struct AirResponse
{
    bool valid{},ducking{};
    float maxspeed{},server_maxspeed{},weapon_maxspeed{},stamina{},duck{},friction{},wishspeed{},wishcap{},acceleration{};
    bool operator==(const AirResponse&) const=default;
};
inline AirResponse air_response(float maxspeed,float airaccelerate,float airmaxwish,float friction,float stamina,float duck,bool ducking,
    float server_maxspeed=260.f,float weapon_maxspeed=260.f)
{
    AirResponse result;
    for(float value:{maxspeed,server_maxspeed,weapon_maxspeed,airaccelerate,airmaxwish,friction,stamina,duck})if(!std::isfinite(value))return result;
    if(maxspeed<=0||server_maxspeed<=0||weapon_maxspeed<=0||airaccelerate<0||airmaxwish<0||friction<0||duck<0||duck>1)return result;
    result.maxspeed=maxspeed;result.stamina=stamina;result.duck=duck;result.friction=friction;result.ducking=ducking;
    result.server_maxspeed=server_maxspeed;result.weapon_maxspeed=weapon_maxspeed;
    const float recovery=std::clamp(1.f-stamina/100.f,0.f,1.f);
    result.wishspeed=(std::min)({maxspeed,server_maxspeed,weapon_maxspeed,260.f})*recovery*recovery;
    if(ducking)result.wishspeed*=1.f-.66f*duck;
    result.wishcap=(std::min)(airmaxwish,result.wishspeed);
    result.acceleration=result.wishspeed*airaccelerate*friction/64.f;
    result.valid=std::isfinite(result.acceleration);return result;
}
// Exact input/policy identity, never a rounded acceleration/outcome bucket.
using CandidateKey = std::array<std::uint32_t, 8>;
inline std::uint32_t float_key(float v) { return std::bit_cast<std::uint32_t>(v == 0.f ? 0.f : v); }
inline bool held_progress(float signed_distance,float start_speed)
{ return std::isfinite(signed_distance)&&std::isfinite(start_speed)&&start_speed>.1f&&signed_distance/start_speed>=.02f/64.f; }
struct Score
{
    int quality{}; // 0 rejected, 1 measured approach, 2 catch, 3 observed continuation
    int held_ticks{}; // completed continuation, never inferred/unrun ticks
    double worst = std::numeric_limits<double>::infinity(), terminal{};
    int catch_tick{};
    CandidateKey key{};
    bool observe(float x, float y, float tx, float ty,
                 const std::array<shared::physics::Coder_t, 3> &coders)
    {
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        const float qx = shared::physics::Quantize(&coders[0], x), qy = shared::physics::Quantize(&coders[1], y);
        terminal = double(qx) * tx + double(qy) * ty;
        if (!std::isfinite(terminal)) return false;
        worst = (std::min)(worst, terminal);
        return true;
    }
};
inline bool better(const Score &a, const Score &b)
{
    if (!a.quality || !std::isfinite(a.worst) || !std::isfinite(a.terminal)) return false;
    if (!b.quality || !std::isfinite(b.worst) || !std::isfinite(b.terminal)) return true;
    if (a.quality != b.quality) return a.quality > b.quality;
    if (a.held_ticks != b.held_ticks) return a.held_ticks > b.held_ticks;
    if (a.worst != b.worst) return a.worst > b.worst;
    if (a.terminal != b.terminal) return a.terminal > b.terminal;
    if (a.catch_tick != b.catch_tick) return a.catch_tick < b.catch_tick;
    return a.key < b.key;
}
// One representable coordinate step toward the wall, including powers of two,
// negative positions, zero and subnormals. Double retains subnormal differences.
inline double normal_spacing(float x, float y, float nx, float ny)
{
    auto step=[](float v,float n) {
        if (n == 0.f) return 0.;
        const float next=std::nextafter(v,n>0 ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity());
        return std::fabs(double(next)-double(v))*std::fabs(double(n));
    };
    return step(x,nx)+step(y,ny);
}
template<class Value, std::size_t Capacity> struct ExactCache
{
    struct Entry { CandidateKey key{}; Value value{}; };
    std::array<Entry, Capacity> entries{};
    std::size_t count{};
    const Value *find(const CandidateKey &key) const
    { for (std::size_t i=0;i<count;++i) if(entries[i].key==key) return &entries[i].value; return nullptr; }
    void add(const CandidateKey &key,const Value &value)
    { if(count<Capacity) entries[count++]={key,value}; }
};
struct TrialObservation
{
    int family{}, horizon{}, ticks{}, catch_tick=-1, held{}, rejected=-1;
    float parameter{}, target{}, yaw{}, when{}, first_vz{}, last_vz{};
    double first_gap{}, last_gap{}, saved{}, progress{};
    std::array<float,3> first_origin{},first_velocity{};
    unsigned flags{},move_type{};
    int closest_tick=-1;
    float closest_vz{};
    double closest_gap{},closest_saved{},closest_progress{},closest_error=std::numeric_limits<double>::infinity();
    unsigned closest_gates{}; // stall, saved, progress, contact checked, contact matched
    double free_gap{};
    int response=-1;
    std::array<float,2> opening{},axes{};

};
struct VerticalContact
{
    // Ballistic reference, not a second native simulation or a predicted catch.
    double free_z{},saved_z{};
    float from_z{},from_vz{},free_vz{},saved_vz{},z{},vz{},hull_top{},duck{};
    std::array<float,3> normal{};
    double plane{};
    float fraction=1;
    bool measured{},supported{},face{},upper{},lower{},start_solid{},trace_limited{},posture_changed{},rise_supported{};
};
struct HoldFailure
{
    bool valid{},expected_valid{};
    int tick=-1,code=-1,horizon{};
    const char* reason="None";
    double gap{},plane_error{},height_span{};
    std::array<float,3> origin{},velocity{},root{},expected_root{},expected_velocity{};
    CandidateKey input{};
    VerticalContact vertical{};
};
struct GeometryCheck
{
    std::array<float,3> origin{};
    double gap{},plane{};
    bool checked{},face{},band_clear{};
    VerticalContact band{};
};
struct DropGeometry { bool checked{};CandidateKey input{};GeometryCheck root{},forecast{}; };
enum LimitCause : unsigned { limit_time=1,limit_trials=2,limit_steps=4,limit_traces=8,limit_fault=16 };
// botox 12-05 eve: Mori 96 / 384. The trial cap ended 5 of 25 rides before search ms ran out; search ms still bounds the CPU
inline constexpr int LUMIA_TRIAL_CAP=160,LUMIA_STEP_CAP=640;
struct LimitSnapshot
{
    unsigned causes{},first{};
    double milliseconds{},allowance{};
    int trials{},steps{},traces_left{},required{};
    const char* phase="None";
};
struct AnchorWork
{
    bool active{},reset{},preventive{},improved{},short_fallback{},stabilized{};
    int trials{},suffix_trials{};
    double gap{},root_error{},forecast_error{},selected_error{},tolerance{},first_error{},terminal_error{};
    const char* reason="Waiting for an observed supported root";
};
struct StationaryWork
{
    bool enabled{},braking{},predicted_stopped{},confirmed{},improved{},support_ready{};
    int trials{},ticks{};
    int prefix_trials{};
    bool selected_prefix{};
    bool rise_continuation{};
    float selected_pressure{},selected_strength{};
    double speed{},forecast_speed{},first_speed{},displacement{};
    AirResponse response;
    int gap_rejected{},ground_rejections{};
    double gap_target{},root_gap_error{},forecast_gap_error{},first_into{},first_target_into{},first_delta_into{};
    int path_rejections{},support_rejections{},speed_rejections{},no_gain{},supported_trials{},improvements{};
    bool best_brake_valid{};
    double best_brake_speed{},best_brake_first{},best_brake_gap{},best_brake_terminal_gap{};
    HoldFailure first_brake_failure;
    int gap_recovery_candidates{};
    bool selected_gap_recovery{};
    int normal_trials{},stable_gap_candidates{},selected_normal_mode{};
    bool selected_stable_gap{};
    double normal_target{},path_travel{},baseline_travel{},gap_envelope{};
};
struct DecisionWork
{
    struct RiseWork {
        bool requested{},proposed{},verified{},selected{},limited{},fault{};
        unsigned trials{},steps{},traces{};
        double milliseconds{},allowance{},height_gain{},vertical_saving{};
        float yaw{},key{},when{};
        const char* reason="Rise acquisition not searched";
    } rise;
    solace_port::head_wallbug::Work head_wallbug;
    struct CrouchWork {
        bool enabled{},preview{},preview_valid{},geometry{},selected{};
        int standing_trials{},crouch_trials{};
        float root_duck{},root_height{},preview_height{},selected_duck{},selected_height{};
    } crouch;
    unsigned root_flags{};
    bool jump_held{},jump_press{},search_started{};
    struct TravelWork {
        bool enabled{},reverse_brake{},braking{},root_valid{},contact{},forecast_contact{};
        int rejected{},coverage_ticks{};
        std::array<float,3> origin{},velocity{};
        std::array<float,2> normal{},tangent{};
        float reference_yaw{},camera_yaw{},raw_forward{},raw_left{},opening_forward{},opening_left{};
        std::uint64_t raw_buttons{};
        double start_speed{},minimum_speed{},first_progress{},total_progress{};
        const char* branch="No published seam route";
        Score score{};
    } travel;
    struct StanceWork {
        bool enabled{},hull_valid{};
        int selected{},transitions{},hull_unavailable{}; // 0 preserve, 1 duck, 2 release
        std::array<int,3> trials{};
        float root_duck{},root_hull{},predicted_duck{},predicted_hull{};
    } stance;
    struct FootWork {
        bool detected{},active{},reserved{},preparing{},crouch{},supported{};
        int probes{},trials{},prepare_ticks{};
        float z{};
        double plane{},gap{},target{};
        const char* reason="No foot-lip proposal";
    } foot;
    StationaryWork stationary;
    AnchorWork anchor;
    YawIntent yaw_intent{};
    std::array<shared::physics::Coder_t,3> coders{};
    int evaluated{},cached{},compared{},continuations{};
    bool encoded{},truncated{};
    Score selected{};
    const char *phase="Entry",*rejected="None";
    std::array<float,3> origin{},velocity{},expected_origin{},expected_velocity{};
    std::array<float,2> normal{};
    double gap{},plane{},hold_gap{};
    float when{},yaw{};
    std::array<unsigned,8> rejects{}; // invalid, ground/type, stall, contact, progress, hold, budget, repeat
    bool root_valid{},expected_valid{},contact{},holding{},retained_hold{};
    int path_ticks{},timed_candidates{},pressure_candidates{},live_hold_ticks{};
    bool sustained{},current_catch{};
    bool warm_checked{},warm_valid{},repair_success{},hold_lost{};
    bool extension_blocked{};
    int repair_attempts{},repair_stop{};
    int catch_trials{},best_partial_held{},proof_trials{},proof_bursts{},backtrack_trials{};
    int entry_cohorts{},unprovable_prefixes{},entry_trials{},future_trials{};
    int pressure_recovery_trials{},pressure_recovery_catches{};
    bool pressure_recovery_success{};
    DropGeometry drop_geometry{};
    LimitSnapshot search_limit{},seed_limit{};
    HoldFailure first_hold_failure{};
    std::array<VerticalContact,4> vertical_ticks{};
    int vertical_count{},upper_queries{},upper_contacts{},lower_queries{};
    bool upper_acquired{},lower_acquired{};
    std::array<TrialObservation,12> observations{};
    unsigned observation_count{};
    TrialObservation strongest{};
    bool have_strongest{};
    int seam_samples{},seam_queries{},seam_refinements{};
    int inner_long_entries{},inner_future_steps{},measured_catches{},later_catches{};
    int approach_trials{},approach_verified{};
    std::array<unsigned,4> seam_responses{};
    double seam_min_target=std::numeric_limits<double>::infinity(),seam_max_target=-std::numeric_limits<double>::infinity();
};
// Installed for one synchronous Texturebug invocation by its adapter.
DecisionWork &decision();
}
