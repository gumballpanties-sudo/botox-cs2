#pragma once
#include "planner.h"
#include "../mori_shared/command.h"
// Mori fireman/command.h + the edgebug/command.h encoder it calls (edge::make_tape, non-guided path), on botox's raw CUserCmd.
// protobuf calls -> raw fields + has bits (mori_shared read_step / write_step / reserve_steps / set_buttons_pb).
namespace mori::movement::fr::edge
{
inline constexpr std::uint64_t owned=0x61e;
using Event=shared::Step;
struct Tape
{
    float forward{},left{},yaw{};
    std::uint64_t buttons[3]{};
    std::array<Event,24> events{};
    int count{};
};
// Mori edgebug/core.h Recipe: only the fields the non-guided encoder reads (Fireman never sets guided / speed_strafe).
struct Recipe
{
    float yaw{};
    int forward=1,left{},duck{},change=-1,duty=64,duty_after=-1;
    float fraction{};
};
inline Tape make_tape(const Recipe &r,int index,const prediction::State &state,std::uint64_t previous,float camera_yaw)
{
    Tape out;out.forward=float(r.forward);out.left=float(r.left);out.yaw=camera_yaw;
    const bool ducked=r.change<0 || index<r.change ? r.duck!=0 : r.duck==0;
    const bool change=index==r.change && r.fraction>0;
    const bool initial_duck=change?r.duck!=0:ducked;
    const std::uint64_t desired=(r.forward>0?8:r.forward<0?16:0)|(r.left>0?512:r.left<0?1024:0)|(initial_duck?4:0);
    const auto push=[&](Event e){out.events[out.count++]=e;};
    float forward=(previous&0x18)?state.last_movement_impulses[0]:0;
    float left=(previous&0x600)?state.last_movement_impulses[1]:0;
    for (std::uint64_t key:{8ull,16ull,512ull,1024ull})
        if ((previous^desired)&key)
        {
            const float delta=(key==8||key==512?1.f:-1.f)*((desired&key)?1.f:-1.f);
            if (key==8||key==16) forward+=delta;else left+=delta;
        }
    push({4|8|16|64,0,false,0,out.forward-forward,out.left-left,0,std::remainder(r.yaw-camera_yaw,360.f)});
    out.buttons[0]=previous&owned;
    auto button=[&](std::uint64_t key,bool held,float when) {
        const auto changed=(out.buttons[0]^(held?key:0))&key;
        if (!changed)return;
        out.buttons[2]|=out.buttons[1]&changed;out.buttons[1]^=changed;out.buttons[0]^=changed;
        push({7,key,held,when});
    };
    for (std::uint64_t key:{8ull,16ull,512ull,1024ull,4ull,2ull}) button(key,(desired&key)!=0,0);
    if (change) button(4,!initial_duck,r.fraction);
    if (r.duty<64 && index>=r.duty_after)
    {
        const float when=float(r.duty)/64;
        push({4|8|16,0,false,when,-out.forward,-out.left});
        // Release edges supply the deltas themselves; neutralize those deltas
        // in the analog entry, retaining exactly quantized 0/1 movement.
        out.events[out.count-1].forward=out.events[out.count-1].left=0;
        for (std::uint64_t key:{8ull,16ull,512ull,1024ull})button(key,false,when);
    }
    push({4|64,0,false,1}); // explicit closing yaw, as native PerfectSilent requires
    for(int i=1;i<out.count;++i){auto v=out.events[i];int j=i;while(j && out.events[j-1].when>v.when){out.events[j]=out.events[j-1];--j;}out.events[j]=v;}
    return out;
}
}

namespace mori::movement::fr
{
inline constexpr std::uint64_t owned=0x61e;
inline std::uint32_t &angle_bits(CMsgQAngle *angles){return *reinterpret_cast<std::uint32_t *>(reinterpret_cast<std::uint8_t *>(angles)+0x10);}
struct CommandGuard
{
    shared::CommandBackup backup;
    float angles[3]{};std::uint32_t bits{};
    bool view{},up{},committed{};float upmove{};
    explicit CommandGuard(CUserCmd &cmd):backup(cmd)
    {
        auto *b=cmd.CSGOUserCmd.BaseUserCmd;if(!b)return;
        view=(b->HasBits&BASE_BITS_VIEWANGLES)&&b->ViewAngles;up=(b->HasBits&BASE_BITS_UPMOVE)!=0;upmove=b->UpMove;
        if(b->ViewAngles){angles[0]=b->ViewAngles->Angle.x;angles[1]=b->ViewAngles->Angle.y;angles[2]=b->ViewAngles->Angle.z;bits=angle_bits(b->ViewAngles);}
    }
    bool restore()
    {
        const bool ok=backup.restore();auto *b=backup.cmd.CSGOUserCmd.BaseUserCmd;if(!b)return false;
        if(view){b->SetBits(BASE_BITS_VIEWANGLES);angle_bits(b->ViewAngles)=bits;b->ViewAngles->Angle=Vector3D(angles[0],angles[1],angles[2]);}
        else {b->ClearBits(BASE_BITS_VIEWANGLES);if(b->ViewAngles){angle_bits(b->ViewAngles)&=~7u;b->ViewAngles->Angle=Vector3D(0.f,0.f,0.f);}}
        if(up)b->SetBits(BASE_BITS_UPMOVE);else b->ClearBits(BASE_BITS_UPMOVE);b->UpMove=up?upmove:0.f;return ok;
    }
    void commit(){committed=true;backup.armed=false;}
    ~CommandGuard(){if(!committed)restore();}
};
inline float view_yaw(const CUserCmd &cmd){const auto *b=cmd.CSGOUserCmd.BaseUserCmd;return b&&b->ViewAngles?b->ViewAngles->Angle.y:0.f;}
inline float view_pitch(const CUserCmd &cmd){const auto *b=cmd.CSGOUserCmd.BaseUserCmd;return b&&b->ViewAngles?b->ViewAngles->Angle.x:0.f;}
inline edge::Tape tape(const Action &a,const prediction::State &state,std::uint64_t previous,float camera_yaw,float camera_pitch)
{
    edge::Recipe recipe;recipe.yaw=a.yaw;recipe.forward=a.forward;recipe.left=a.left;recipe.duck=a.duck;
    recipe.duty=std::clamp(int(std::round(a.duty*64)),1,64);
    auto result=edge::make_tape(recipe,0,state,previous&~2ull,camera_yaw);
    result.buttons[0]|=previous&2;
    const auto button=[&](bool held,float when){const auto changed=(result.buttons[0]^(held?2ull:0ull))&2ull;if(!changed)return;
        result.buttons[2]|=result.buttons[1]&changed;result.buttons[1]^=changed;result.buttons[0]^=changed;
        result.events[result.count++]={7,2,held,when};};
    if(a.jump==2)button(false,0);
    button(a.jump!=0,std::clamp(a.when,0.f,.875f));
    // These are movement-subtick angles. The visible/base/shoot view is retained.
    result.events[0].fields|=32;result.events[0].pitch=std::remainder(a.pitch-camera_pitch,360.f);
    for(int i=1;i<result.count;++i)if((result.events[i].fields&64)&&result.events[i].when==1)result.events[i].fields|=32;
    for(int i=1;i<result.count;++i){auto e=result.events[i];int j=i;while(j&&result.events[j-1].when>e.when){result.events[j]=result.events[j-1];--j;}result.events[j]=e;}
    return result;
}
inline bool publish(CUserCmd &cmd,const edge::Tape &t)
{
    auto *b=cmd.CSGOUserCmd.BaseUserCmd;
    if(!b||t.count<0||t.count>24)return false;
    const int old=b->SubtickMoves.nCurrentSize;if(old<0||old>64)return false;
    std::array<shared::Step,64> events{};int count=0;
    const auto push=[&](const auto &e){if(count==64)return false;events[count++]=e;return true;};
    for(int i=0;i<old;++i)
    {
        const auto *entry=shared::step_at(b,i);if(!entry)return false;
        auto e=shared::read_step(*entry);e.button&=~owned;if(!e.button)e.fields&=~3u;
        e.fields&=~(8u|16u|32u|64u);if((e.fields&~4u)&&!push(e))return false;
    }
    bool rebased=false;
    for(int i=0;i<t.count;++i)
    {
        auto e=t.events[i];if((e.fields&64)&&!rebased){e.yaw=std::remainder(t.yaw+e.yaw-view_yaw(cmd),360.f);rebased=true;}
        if(!push(e))return false;
    }
    for(int i=1;i<count;++i){auto e=events[i];int j=i;while(j&&events[j-1].when>e.when){events[j]=events[j-1];--j;}events[j]=e;}
    if(!shared::reserve_steps(cmd,count))return false;
    for(int i=0;i<count;++i){auto *s=shared::step_at(b,i);if(!s)return false;shared::write_step(*s,events[i]);}
    b->SetBits(BASE_BITS_FORWARDMOVE|BASE_BITS_LEFTMOVE|BASE_BITS_UPMOVE);
    b->ForwardMove=t.forward;b->SideMove=t.left;b->UpMove=0;
    auto &buttons=cmd.ButtonState;
    buttons.Value=(buttons.Value&~owned)|(t.buttons[0]&owned);
    buttons.ValueChanged=(buttons.ValueChanged&~owned)|(t.buttons[1]&owned);
    buttons.ValueScroll=(buttons.ValueScroll&~owned)|(t.buttons[2]&owned);
    shared::set_buttons_pb(cmd);
    return true;
}
}
