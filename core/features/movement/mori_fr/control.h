#pragma once
#include "planner.h"
namespace mori::movement::fr
{
struct ExitState
{
    bool grounded{};unsigned ground_sequence{};float ground_z{};
    void observe(const prediction::State &s,unsigned sequence)
    {if(ground(s)){grounded=true;ground_sequence=sequence;ground_z=s.origin[2];}}
    bool rising(const prediction::State &s,unsigned sequence)const
    {
        return grounded&&sequence-ground_sequence<=3&&!ground(s)&&
            s.velocity[2]>20&&s.origin[2]>ground_z+.1f;
    }
};
struct Decision
{
    bool valid{};unsigned sequence{};prediction::State root{},expected{};
    Action action{};Target target{};End end=End::none;bool truncated{};
    std::uint64_t previous_buttons{};
    // Render-time reprediction may be between the original start and endpoint.
    // Never extend this envelope on reapplication or across commands.
    bool compatible(const prediction::State &s,unsigned command,Vec half,Vec original_half)const
    {
        if(!valid||sequence!=command||s.tick<root.tick||s.tick>root.tick+1||
            std::abs(half.z-original_half.z)>.1f)return false;
        for(int i=0;i<3;++i)
            if(s.origin[i]<(std::min)(root.origin[i],expected.origin[i])-2||
               s.origin[i]>(std::max)(root.origin[i],expected.origin[i])+2)return false;
        return finite(s);
    }
};
inline bool rising_step(const prediction::State &before,const prediction::State &after)
{
    return !ground(after)&&after.velocity[2]>20&&after.origin[2]>before.origin[2]&&
        after.velocity[2]>=before.velocity[2]-25;
}
inline bool safe_reapplication(const Decision &d,const prediction::State &before,const prediction::State &after,Vec half)
{
    if(!finite(after))return false;
    if(!ground(before)&&before.velocity[2]>20&&d.end==End::launch)return rising_step(before,after);
    // The original full forecast already reserved root..root+1 reprediction.
    // A compatible later callback may consume that reserve, not require it twice.
    if(d.end==End::catching&&d.action.jump==1&&floor_exit(d.target,half)&&ladder(after)&&
        !fastfall_catch(after,d.target,half,(std::min)(before.velocity[2],d.root.velocity[2]),0))return false;
    if(ladder(before))
    {
        if(ladder(after))return face_matches(after,d.target)&&
            (after.origin[2]<=before.origin[2]+.1f||ground_jump(before,after,d.action));
        return (exit_ready(before,d.target,half)||ground(after))&&(launched(before,after,d.target.normal)||ground(after));
    }
    if(ladder(after))return d.end==End::catching&&face_matches(after,d.target);
    if(d.end==End::launch)return !ladder(after);
    return !ground(after)&&after.origin[2]<=before.origin[2]+.1f;
}
}
