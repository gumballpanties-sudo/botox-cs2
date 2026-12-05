#include "command.h"
#include <cmath>
namespace mori::movement::shared {
constexpr std::uint64_t owned=0x61c;
static physics::CmdIn_t transition_command(const physics::State_t &state,const physics::CmdIn_t &original,
    float yaw,float target_forward,float target_left,std::uint64_t desired)
{
    physics::CmdIn_t cmd{};
    cmd.yaw=original.yaw;cmd.pitch=original.pitch;
    cmd.f0=std::bit_cast<int>(target_forward);cmd.f4=std::bit_cast<int>(target_left);
    for(int i=0;i<3;++i)cmd.buttons[i]=original.buttons[i]&~owned;
    auto push=[&](physics::CmdInEntry_t e){if(cmd.count>=32){cmd.count=-1;return false;}cmd.e[cmd.count]=e;cmd.order[cmd.count]=cmd.count;++cmd.count;return true;};
    float forward=(state.buttons[0]&0x18)?state.cmdMove.x:0.f;
    float left=(state.buttons[0]&0x600)?state.cmdMove.y:0.f;
    if(!std::isfinite(forward) || !std::isfinite(left) || !std::isfinite(yaw) ||
       !std::isfinite(target_forward) || !std::isfinite(target_left))
    {cmd.count=-1;return cmd;}
    // Neutralize the impending key transitions first. In particular S -> W
    // contributes two +1 edges; writing those before the analog correction can
    // transiently exceed the command validator's +/-2 input range.
    for(std::uint64_t key:{8ull,16ull,512ull,1024ull})
        if((state.buttons[0]^desired)&key)
        {
            const float delta=(key==8||key==512?1.f:-1.f)*((desired&key)?1.f:-1.f);
            if(key==8||key==16)forward+=delta;else left+=delta;
        }
    physics::CmdInEntry_t analog{};
    analog.hasFwd=analog.hasSide=analog.hasYaw=1;
    analog.fwd=target_forward-forward;analog.side=target_left-left;
    analog.dyaw=std::remainder(yaw-original.yaw,360.f);
    if(!push(analog))return cmd;
    for(std::uint64_t key:{8ull,16ull,512ull,1024ull,4ull})
    {
        const bool held=(desired&key)!=0;
        const bool changed=((state.buttons[0]^desired)&key)!=0;
        cmd.buttons[0]|=held?key:0;
        cmd.buttons[1]|=changed?key:0;
        if(changed)
        {
            physics::CmdInEntry_t e{};e.button=key;e.pressed=held;
            if(!push(e))return cmd;
        }
    }
    // Preserve non-owned button events at their original time. Publication also
    // retains button types outside this simulator's movement validator.
    for(int i=0;i<original.count && i<32;++i)
    {
        auto e=original.e[i];e.button&=~owned;e.hasFwd=e.hasSide=e.hasYaw=0;
        if((e.hasPitch || (e.button && (e.button&~0xe1full)==0)) && !push(e))return cmd;
    }
    // CMoveWriter::PerfectSilent: yaw belongs to the interval ending at a
    // subtick. Keep a blank closing entry at 1, otherwise the implicit closing
    // entry restores the camera yaw for the entire final movement interval.
    physics::CmdInEntry_t closing{};closing.when=1;closing.hasYaw=1;
    if(!push(closing))return cmd;
    // Insertion sort is stable and allocation-free. Angles stay in subticks;
    // the original base and input-history view angles are never replaced.
    for(int i=1;i<cmd.count;++i){auto e=cmd.e[i];int j=i;while(j && cmd.e[j-1].when>e.when){cmd.e[j]=cmd.e[j-1];--j;}cmd.e[j]=e;}
    return cmd;
}
physics::CmdIn_t release_command(const physics::State_t &state,const physics::CmdIn_t &original)
{
    return transition_command(state,original,original.yaw,std::bit_cast<float>(original.f0),
        std::bit_cast<float>(original.f4),original.buttons[0]&owned);
}
}
