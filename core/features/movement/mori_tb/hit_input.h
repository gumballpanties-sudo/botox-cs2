#pragma once
#include "yaw_diagnostics.h"
#include <cstdio>
#include <string>
namespace mori::movement::texturebug
{
// Published command observation, never a trial or the later camera direction.
struct HitInput
{
    unsigned command{};
    float yaw{},forward{},left{};
    bool valid{},phased{};
};
inline HitInput hit_input(unsigned command,const YawTape& tape)
{
    HitInput out;out.command=command;
    out.valid=command&&tape.present&&tape.has_view&&tape.finite&&tape.ordered&&!tape.truncated;
    if(!out.valid)return out;
    out.yaw=float(std::remainder(double(tape.opening_sum),360.));out.forward=tape.forward;out.left=tape.left;
    for(int i=0;i<tape.count;++i)if(tape.steps[i].when>0&&tape.steps[i].when<1&&
        (tape.steps[i].yaw!=0||tape.steps[i].forward!=0||tape.steps[i].left!=0||
         (tape.steps[i].button&0x618)))out.phased=true;
    return out;
}
inline std::string hit_message(const HitInput& input)
{
    char text[192];
    std::snprintf(text,sizeof(text),"tb with yaw %.4f | move %.4f / %.4f%s",input.yaw,input.forward,input.left,
        input.phased?" (opening input; subtick phases)":"");
    return text;
}
}
