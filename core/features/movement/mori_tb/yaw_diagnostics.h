#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
class CUserCmd;

namespace mori::movement::texturebug
{
inline float yaw_difference(float a,float b)
{
    if(!std::isfinite(a)||!std::isfinite(b))return 0;
    // Double subtraction retains tiny drift across equivalent +/-360 bases.
    return float(std::remainder(double(a)-double(b),360.));
}
// A read-only serialized-command observation. The sums describe float tape
// arithmetic, not an independently observed engine movement heading.
struct YawTape
{
    struct Step {
        float when{},yaw{},pitch{},forward{},left{};
        std::uint64_t button{};
        unsigned presence{};bool pressed{};
        bool operator==(const Step&)const=default;
    };
    std::array<Step,64> steps{};
    int count{},total{},mouse_x{},mouse_y{};
    float view{},pitch{},forward{},left{},opening_sum{},end_sum{};
    std::array<std::uint64_t,3> buttons{};
    bool present{},has_view{},finite=true,truncated{},ordered=true;
};
// Body on botox CUserCmd raw structs (host.cpp); Mori read the protobuf API.
YawTape capture_yaw(const CUserCmd* cmd);
struct YawIntent
{
    bool context{},wall{},selected{},original{},rebuild{},silent{},subtick{},lock_reference{},view_tangent{};
    float camera{},reference{},target{},key{},when=-1,phase_yaw{},opening_forward{},opening_left{},along{},into{};
    std::array<float,2> normal{};
};
struct YawCapture
{
    bool enabled{},validated{},latest_rebuild{},heading_applicable{};
    YawIntent intent;
    YawTape incoming,outgoing,first_validated;
    unsigned rebuilds{},encoding_changes{},heading_changes{};
    float validated_camera{},max_camera_change{},max_heading_change{},opening_error{};
};
inline void accumulate_yaw(YawCapture& now,const YawCapture* previous,bool rebuild,bool validated)
{
    now.latest_rebuild=rebuild;
    if(rebuild&&previous&&previous->enabled) {
        now.validated=previous->validated;now.first_validated=previous->first_validated;
        now.validated_camera=previous->validated_camera;now.rebuilds=previous->rebuilds+1;
        now.encoding_changes=previous->encoding_changes;now.heading_changes=previous->heading_changes;
        now.max_camera_change=previous->max_camera_change;now.max_heading_change=previous->max_heading_change;
        if(now.validated&&now.outgoing.present&&now.outgoing.finite) {
            const auto& a=now.outgoing;const auto& b=now.first_validated;
            bool different=std::bit_cast<unsigned>(a.view)!=std::bit_cast<unsigned>(b.view)||a.total!=b.total||a.forward!=b.forward||a.left!=b.left;
            for(int i=0;i<(std::min)(a.count,b.count);++i)different|=!(a.steps[i]==b.steps[i]);
            now.encoding_changes+=different;
            const float delta=std::fabs(yaw_difference(a.opening_sum,b.opening_sum));
            now.heading_changes+=delta!=0;
            now.max_heading_change=(std::max)(now.max_heading_change,delta);
            now.max_camera_change=(std::max)(now.max_camera_change,std::fabs(yaw_difference(now.incoming.view,now.validated_camera)));
        }
    } else if(validated&&now.outgoing.present) {
        now.validated=true;now.first_validated=now.outgoing;now.validated_camera=now.incoming.view;
    }
    now.heading_applicable=now.intent.selected&&!now.intent.original&&now.outgoing.has_view&&now.outgoing.finite&&
        now.outgoing.ordered&&!now.outgoing.truncated&&std::isfinite(now.intent.target)&&(now.outgoing.forward!=0||now.outgoing.left!=0);
    if(now.heading_applicable)now.opening_error=yaw_difference(now.outgoing.opening_sum,now.intent.target);
}
}
