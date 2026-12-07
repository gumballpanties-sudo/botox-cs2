#pragma once
#include "physics.h"
#include "../../cmd_buttons.h"
#include "../../../../valve/structs/c_user_cmd.h"
#include <array>
#include <bit>
namespace mori::movement::shared
{
physics::CmdIn_t transition_command(const physics::State_t &state,const physics::CmdIn_t &original,
    float yaw,float target_forward,float target_left,std::uint64_t desired);
physics::CmdIn_t release_command(const physics::State_t &,const physics::CmdIn_t &);
// Mori velocity_jb::detail::Step: protobuf has-bits 1 button, 2 pressed, 4 when, 8 forward, 16 left, 32 pitch, 64 yaw.
struct Step
{
    unsigned fields{};std::uint64_t button{};bool pressed{};
    float when{},forward{},left{},pitch{},yaw{};
};
inline Step read_step(const CSubtickMoveStep &v)
{
    Step s;const auto bits=v.HasBits;
    if(bits&MOVESTEP_BITS_BUTTON){s.fields|=1;s.button=v.Buttons;}
    if(bits&MOVESTEP_BITS_PRESSED){s.fields|=2;s.pressed=v.Pressed;}
    if(bits&MOVESTEP_BITS_WHEN){s.fields|=4;s.when=v.When;}
    if(bits&MOVESTEP_BITS_ANALOG_FORWARD_DELTA){s.fields|=8;s.forward=v.AnalogForwardDelta;}
    if(bits&MOVESTEP_BITS_ANALOG_LEFT_DELTA){s.fields|=16;s.left=v.AnalogLeftDelta;}
    if(bits&MOVESTEP_BITS_ANALOG_PITCH_DELTA){s.fields|=32;s.pitch=v.AnalogPitchDelta;}
    if(bits&MOVESTEP_BITS_ANALOG_YAW_DELTA){s.fields|=64;s.yaw=v.AnalogYawDelta;}
    return s;
}
inline void write_step(CSubtickMoveStep &v,const Step &s)
{
    v.HasBits=(v.HasBits&~0x7fu)|(s.fields&0x7fu);
    v.Buttons=(s.fields&1)?s.button:0;v.Pressed=(s.fields&2)?s.pressed:false;v.When=(s.fields&4)?s.when:0.f;
    v.AnalogForwardDelta=(s.fields&8)?s.forward:0.f;v.AnalogLeftDelta=(s.fields&16)?s.left:0.f;
    v.AnalogPitchDelta=(s.fields&32)?s.pitch:0.f;v.AnalogYawDelta=(s.fields&64)?s.yaw:0.f;
}
inline CSubtickMoveStep *step_at(CBaseUserCmdPB *b,int i)
{
    auto &m=b->SubtickMoves;
    return (m.pRep&&i>=0&&i<m.nCurrentSize&&i<m.pRep->nAllocatedSize)?m.pRep->tElements[i]:nullptr;
}
// Grow the step list to count through the game's own allocator; false leaves the size as it was.
inline bool reserve_steps(CUserCmd &cmd,int count)
{
    auto &m=cmd.CSGOUserCmd.BaseUserCmd->SubtickMoves;const int old=m.nCurrentSize;
    while(m.nCurrentSize<count)
    {const int n=m.nCurrentSize;if(!CmdButtons::AcquireSubtickStep(&cmd)||m.nCurrentSize!=n+1){m.nCurrentSize=old;return false;}}
    m.nCurrentSize=count;return true;
}
inline void set_buttons_pb(CUserCmd &cmd)
{
    auto *b=cmd.CSGOUserCmd.BaseUserCmd;if(!b->ButtonState)return;
    b->SetBits(BASE_BITS_BUTTONS);auto *p=b->ButtonState;
    p->SetBits(BUTTON_STATE_PB_BITS_BUTTONSTATE1|BUTTON_STATE_PB_BITS_BUTTONSTATE2|BUTTON_STATE_PB_BITS_BUTTONSTATE3);
    p->ButtonPressed=cmd.ButtonState.Value;p->ButtonChanged=cmd.ButtonState.ValueChanged;p->ButtonScroll=cmd.ButtonState.ValueScroll;
}
// Native protobufs are edited in place. All allocation is completed before
// publication; an unavailable slot leaves the input intact.
struct CommandBackup
{
    CUserCmd &cmd;
    std::array<Step,64> steps{};
    int count{};
    float forward{},left{};
    bool has_forward{},has_left{},has_buttons{};
    std::uint64_t buttons[3]{};
    std::uint64_t pb[3]{};
    std::uint32_t pb_bits{};
    bool armed=true;
    bool *fault{};
    explicit CommandBackup(CUserCmd &c,bool *failure=nullptr):cmd(c),fault(failure)
    {
        auto *b=c.CSGOUserCmd.BaseUserCmd;
        if(!b){count=-1;return;}
        count=b->SubtickMoves.nCurrentSize;
        if(count<0 || count>64){count=-1;return;}
        for(int i=0;i<count;++i){auto *s=step_at(b,i);if(!s){count=-1;return;}steps[i]=read_step(*s);}
        forward=b->ForwardMove;left=b->SideMove;has_forward=(b->HasBits&BASE_BITS_FORWARDMOVE)!=0;has_left=(b->HasBits&BASE_BITS_LEFTMOVE)!=0;
        buttons[0]=c.ButtonState.Value;buttons[1]=c.ButtonState.ValueChanged;buttons[2]=c.ButtonState.ValueScroll;
        has_buttons=(b->HasBits&BASE_BITS_BUTTONS)!=0;
        if(const auto *p=b->ButtonState){pb[0]=p->ButtonPressed;pb[1]=p->ButtonChanged;pb[2]=p->ButtonScroll;pb_bits=p->HasBits;}
    }
    ~CommandBackup(){if(armed && count>=0 && !restore() && fault)*fault=true;}
    bool restore()
    {
        if(count<0)return false;
        auto *b=cmd.CSGOUserCmd.BaseUserCmd;auto &list=b->SubtickMoves;
        if(count && (!list.pRep || list.pRep->nAllocatedSize<count))return false;
        list.nCurrentSize=count;
        for(int i=0;i<count;++i){auto *s=step_at(b,i);if(!s)return false;write_step(*s,steps[i]);}
        b->ForwardMove=has_forward?forward:0.f;b->SideMove=has_left?left:0.f;
        if(has_forward)b->SetBits(BASE_BITS_FORWARDMOVE);else b->ClearBits(BASE_BITS_FORWARDMOVE);
        if(has_left)b->SetBits(BASE_BITS_LEFTMOVE);else b->ClearBits(BASE_BITS_LEFTMOVE);
        cmd.ButtonState.Value=buttons[0];cmd.ButtonState.ValueChanged=buttons[1];cmd.ButtonState.ValueScroll=buttons[2];
        if(auto *p=b->ButtonState){p->ButtonPressed=pb[0];p->ButtonChanged=pb[1];p->ButtonScroll=pb[2];p->HasBits=pb_bits;}
        if(has_buttons)b->SetBits(BASE_BITS_BUTTONS);else b->ClearBits(BASE_BITS_BUTTONS);
        armed=false;return true;
    }
};
inline bool publish(CUserCmd &cmd,const physics::CmdIn_t &tape)
{
    constexpr std::uint64_t mask=0x61c;
    auto *b=cmd.CSGOUserCmd.BaseUserCmd;
    if(!b || tape.count<0 || tape.count>32)return false;
    const int old=b->SubtickMoves.nCurrentSize;
    if(old<0 || old>64)return false;
    std::array<Step,64> output{};int count=0;
    auto push=[&](Step s){if(count>=32)return false;output[count++]=s;return true;};
    for(int i=0;i<old;++i)
    {
        const auto *s=step_at(b,i);if(!s)return false;
        auto v=read_step(*s);v.button&=~mask;
        if(!v.button)v.fields&=~3u;
        v.fields&=~(8u|16u|64u);
        if((v.fields&~4u) && !push(v))return false;
    }
    for(int i=0;i<tape.count;++i)
    {
        const auto &e=tape.e[i];Step s{};
        s.when=e.when;s.fields=4;
        if(e.button&mask){s.fields|=3;s.button=e.button&mask;s.pressed=e.pressed;}
        if(e.hasFwd){s.fields|=8;s.forward=e.fwd;}
        if(e.hasSide){s.fields|=16;s.left=e.side;}
        if(e.hasYaw){s.fields|=64;s.yaw=e.dyaw;}
        // Pitch is represented in the private tape for prediction, but its
        // native event above already owns publication. Do not duplicate it.
        if(s.fields!=4 && !push(s))return false;
    }
    for(int i=1;i<count;++i){auto v=output[i];int j=i;while(j && output[j-1].when>v.when){output[j]=output[j-1];--j;}output[j]=v;}
    if(!reserve_steps(cmd,count))return false;
    for(int i=0;i<count;++i){auto *s=step_at(b,i);if(!s)return false;write_step(*s,output[i]);}
    b->SetBits(BASE_BITS_FORWARDMOVE|BASE_BITS_LEFTMOVE);
    b->ForwardMove=std::bit_cast<float>(tape.f0);b->SideMove=std::bit_cast<float>(tape.f4);
    auto &v=cmd.ButtonState;
    v.Value=(v.Value&~mask)|(tape.buttons[0]&mask);
    v.ValueChanged=(v.ValueChanged&~mask)|(tape.buttons[1]&mask);
    v.ValueScroll=(v.ValueScroll&~mask)|(tape.buttons[2]&mask);
    set_buttons_pb(cmd);
    return true;
}
}
