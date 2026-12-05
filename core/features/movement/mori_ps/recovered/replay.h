#pragma once
#include "private_model.h"
#include <bit>
#include <cmath>
#include <algorithm>
namespace mori::movement::pixelsurf::recovered
{
// Only primary/secondary fire is excluded from a negative movement key. View
// rebasing is offered separately and must pass exact private endpoint equality.
// Duck, jump, use, walk, direction and analog phases stay keyed.
inline constexpr std::uint64_t replay_passthrough=0x801;
inline bool same_float(float a,float b){return std::bit_cast<std::uint32_t>(a)==std::bit_cast<std::uint32_t>(b);}
inline bool same_movement(const CommandFrame &a,const CommandFrame &b,bool rebase_view=false)
{
    if(a.count>a.steps.size()||b.count>b.steps.size())return false;
    if(!same_float(a.forward,b.forward)||!same_float(a.left,b.left)||!same_float(a.up,b.up)||!same_float(a.roll,b.roll)||
       (!rebase_view&&(!same_float(a.yaw,b.yaw)||!same_float(a.pitch,b.pitch))))return false;
    if(((a.held^b.held)|(a.changed^b.changed)|(a.scroll^b.scroll))&~replay_passthrough)return false;
    const auto next=[&](const CommandFrame &c,unsigned &i)->const CommandStep *{
        while(i<c.count){const auto &s=c.steps[i++];if((s.button&~replay_passthrough)||s.has_forward||s.has_left||(!rebase_view&&(s.has_yaw||s.has_pitch)))return &s;}return nullptr;};
    unsigned i=0,j=0;
    for(;;)
    {
        const auto *x=next(a,i),*y=next(b,j);if(!x||!y)return x==y;
        const auto button=x->button&~replay_passthrough;
        if(button!=(y->button&~replay_passthrough)||(button&&x->pressed!=y->pressed)||!same_float(x->when,y->when)||
           x->has_forward!=y->has_forward||x->has_left!=y->has_left||(!rebase_view&&(x->has_yaw!=y->has_yaw||x->has_pitch!=y->has_pitch)))return false;
        if((x->has_forward&&!same_float(x->forward_delta,y->forward_delta))||(x->has_left&&!same_float(x->left_delta,y->left_delta))||
           (!rebase_view&&x->has_yaw&&!same_float(x->yaw_delta,y->yaw_delta))||(!rebase_view&&x->has_pitch&&!same_float(x->pitch_delta,y->pitch_delta)))return false;
    }
}
// Reuse the physical movement tape, with the CURRENT fire/pitch tape. The
// visible base camera/mouse is never written. Compensate yaw at time zero so
// every cached movement interval retains its world heading, even if the first
// later yaw event is not at zero. Capacity failure leaves the caller untouched.
inline bool replay_command(const CommandFrame &saved,const CommandFrame &current,CommandFrame &output)
{
    if(saved.count>32||current.count>current.steps.size())return false;
    CommandFrame out=saved;out.count=0;out.yaw=current.yaw;out.pitch=current.pitch;out.roll=current.roll;out.up=current.up;
    out.held=(saved.held&~replay_passthrough)|(current.held&replay_passthrough);
    out.changed=(saved.changed&~replay_passthrough)|(current.changed&replay_passthrough);
    out.scroll=(saved.scroll&~replay_passthrough)|(current.scroll&replay_passthrough);
    const auto append=[&](CommandStep s){if(out.count>=32)return false;out.steps[out.count++]=s;return true;};
    for(unsigned i=0;i<saved.count;++i)
    {
        auto s=saved.steps[i];s.button&=~replay_passthrough;s.has_pitch=0;s.pitch_delta=0;
        if((s.button||s.has_forward||s.has_left||s.has_yaw)&&!append(s))return false;
    }
    const float delta=std::remainder(saved.yaw-current.yaw,360.f);
    if(!std::isfinite(delta))return false;
    if(delta!=0)
    {
        CommandStep *opening=nullptr;for(unsigned i=0;i<out.count;++i)if(out.steps[i].has_yaw&&out.steps[i].when==0){opening=&out.steps[i];break;}
        if(opening)opening->yaw_delta+=delta;
        else {CommandStep s;s.has_yaw=1;s.yaw_delta=delta;if(!append(s))return false;}
        // BuildSplits gives its implicit when=1 endpoint the BASE camera yaw,
        // not the accumulated event yaw. Preserve that last interval as well.
        bool terminal=false;for(unsigned i=0;i<out.count;++i)terminal|=out.steps[i].when==1;
        if(!terminal)
        {
            float yaw=saved.yaw;for(unsigned i=0;i<saved.count;++i)if(saved.steps[i].has_yaw)yaw+=saved.steps[i].yaw_delta;
            CommandStep s;s.when=1;s.has_yaw=1;s.yaw_delta=saved.yaw-yaw;if(!append(s))return false;
        }
    }
    for(unsigned i=0;i<current.count;++i)
    {
        auto s=current.steps[i];s.button&=replay_passthrough;s.has_forward=s.has_left=s.has_yaw=0;
        s.forward_delta=s.left_delta=s.yaw_delta=0;
        if((s.button||s.has_pitch)&&!append(s))return false;
    }
    for(unsigned i=1;i<out.count;++i)for(unsigned j=i;j&&out.steps[j].when<out.steps[j-1].when;--j)std::swap(out.steps[j],out.steps[j-1]);
    for(unsigned i=0;i<out.count;++i)out.indices[i]=int(i);
    output=out;return true;
}
enum InputChange : unsigned {root_changed=1,rules_changed=2,options_changed=4,hull_changed=8,axes_changed=16,buttons_changed=32,view_changed=64,phases_changed=128};
inline bool same_endpoint(const ModelState &a,const ModelState &b)
{
    // The complete private next state must agree, apart from the two forwarded
    // fire bits in button words. Do not equate merely nearby landing positions.
    for(unsigned i=0;i<a.bytes.size();++i)if((i<0xc0||i>=0xd8)&&a.bytes[i]!=b.bytes[i])return false;
    for(unsigned i=0xc0;i<0xd8;i+=8)if((a.read<std::uint64_t>(i)^b.read<std::uint64_t>(i))&~replay_passthrough)return false;
    return true;
}
inline unsigned input_changes(const CommandFrame &a,const CommandFrame &b)
{
    unsigned mask=0;
    if(!same_float(a.forward,b.forward)||!same_float(a.left,b.left)||!same_float(a.up,b.up))mask|=axes_changed;
    if(a.held!=b.held||a.changed!=b.changed||a.scroll!=b.scroll)mask|=buttons_changed;
    if(!same_float(a.yaw,b.yaw)||!same_float(a.pitch,b.pitch)||!same_float(a.roll,b.roll))mask|=view_changed;
    if(a.count!=b.count)mask|=phases_changed;
    for(unsigned i=0;i<(std::min)(a.count,b.count)&&i<a.steps.size();++i)
    {
        const auto &x=a.steps[i],&y=b.steps[i];
        if(x.button!=y.button||x.pressed!=y.pressed||!same_float(x.when,y.when)||x.has_forward!=y.has_forward||x.has_left!=y.has_left||
           x.has_yaw!=y.has_yaw||x.has_pitch!=y.has_pitch||!same_float(x.forward_delta,y.forward_delta)||!same_float(x.left_delta,y.left_delta)||
           !same_float(x.yaw_delta,y.yaw_delta)||!same_float(x.pitch_delta,y.pitch_delta))mask|=phases_changed;
    }
    return mask;
}
}
