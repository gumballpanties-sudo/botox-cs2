#pragma once
#include "recovered/pixel_search.h"
#include "../mori_shared/command.h"
#include <cmath>
namespace mori::movement::pixelsurf
{
inline std::uint32_t &angle_bits(CBaseUserCmdPB *b){return *reinterpret_cast<std::uint32_t *>(reinterpret_cast<std::uint8_t *>(b->ViewAngles)+0x10);}
struct Transaction
{
    shared::CommandBackup input;
    bool view{},mouse[2]{},up{};std::uint32_t axes{};float angles[3]{},vertical{};int delta[2]{};
    explicit Transaction(CUserCmd &cmd,bool *fault=nullptr):input(cmd,fault)
    {
        auto *b=cmd.CSGOUserCmd.BaseUserCmd;if(!b)return;
        view=(b->HasBits&BASE_BITS_VIEWANGLES)!=0;
        if(b->ViewAngles){axes=angle_bits(b);angles[0]=b->ViewAngles->Angle.x;angles[1]=b->ViewAngles->Angle.y;angles[2]=b->ViewAngles->Angle.z;}
        mouse[0]=(b->HasBits&BASE_BITS_MOUSEDX)!=0;mouse[1]=(b->HasBits&BASE_BITS_MOUSEDY)!=0;delta[0]=b->MouseDX;delta[1]=b->MouseDY;
        up=(b->HasBits&BASE_BITS_UPMOVE)!=0;vertical=b->UpMove;
    }
    bool restore()
    {
        if(!input.armed)return true;if(!input.restore())return false;auto *b=input.cmd.CSGOUserCmd.BaseUserCmd;
        if(b->ViewAngles){angle_bits(b)=axes;b->ViewAngles->Angle.x=angles[0];b->ViewAngles->Angle.y=angles[1];b->ViewAngles->Angle.z=angles[2];}
        if(view)b->SetBits(BASE_BITS_VIEWANGLES);else b->ClearBits(BASE_BITS_VIEWANGLES);
        b->MouseDX=delta[0];b->MouseDY=delta[1];
        if(mouse[0])b->SetBits(BASE_BITS_MOUSEDX);else b->ClearBits(BASE_BITS_MOUSEDX);
        if(mouse[1])b->SetBits(BASE_BITS_MOUSEDY);else b->ClearBits(BASE_BITS_MOUSEDY);
        b->UpMove=vertical;if(up)b->SetBits(BASE_BITS_UPMOVE);else b->ClearBits(BASE_BITS_UPMOVE);return true;
    }
    void commit(){input.armed=false;}
    ~Transaction(){if(!restore()&&input.fault)*input.fault=true;}
};
// The recovered command contains the complete captured stream. Publish it once
// through the game's step allocator; no second direction/pitch event merge.
inline bool publish(CUserCmd &cmd,const recovered::CommandFrame &frame)
{
    auto *old=cmd.CSGOUserCmd.BaseUserCmd;
    if(!old||frame.count>32)return false;
    const float yaw=old->ViewAngles?old->ViewAngles->Angle.y:0.f,pitch=old->ViewAngles?old->ViewAngles->Angle.x:0.f,
        roll=old->ViewAngles?old->ViewAngles->Angle.z:0.f;
    // The recovered silent publisher must keep the visible camera/up axis.
    // Do not silently turn it into a visible aim/camera writer on mismatch.
    if(frame.yaw!=yaw||frame.pitch!=pitch||frame.roll!=roll||frame.up!=old->UpMove)return false;
    for(float v:{frame.forward,frame.left,frame.yaw,frame.pitch,frame.roll,frame.up})if(!std::isfinite(v))return false;
    float previous=0;
    for(unsigned i=0;i<frame.count;++i)
    {
        const auto &s=frame.steps[i];if(!std::isfinite(s.when)||s.when<previous||s.when>1)return false;previous=s.when;
        for(float v:{s.forward_delta,s.left_delta,s.yaw_delta,s.pitch_delta})if(!std::isfinite(v))return false;
    }
    shared::CommandBackup backup(cmd);if(backup.count<0)return false;
    if(!shared::reserve_steps(cmd,int(frame.count)))return false;
    auto *b=cmd.CSGOUserCmd.BaseUserCmd;
    for(unsigned i=0;i<frame.count;++i)
    {
        const auto &s=frame.steps[i];shared::Step value;value.fields=7;value.when=s.when;value.button=s.button;value.pressed=s.pressed;
        if(s.has_forward){value.fields|=8;value.forward=s.forward_delta;}if(s.has_left){value.fields|=16;value.left=s.left_delta;}
        if(s.has_pitch){value.fields|=32;value.pitch=s.pitch_delta;}if(s.has_yaw){value.fields|=64;value.yaw=s.yaw_delta;}
        auto *step=shared::step_at(b,int(i));if(!step)return false;
        shared::write_step(*step,value);
    }
    b->SetBits(BASE_BITS_FORWARDMOVE|BASE_BITS_LEFTMOVE);b->ForwardMove=frame.forward;b->SideMove=frame.left;
    cmd.ButtonState.Value=frame.held;cmd.ButtonState.ValueChanged=frame.changed;cmd.ButtonState.ValueScroll=frame.scroll;
    shared::set_buttons_pb(cmd);
    backup.armed=false;return true;
}
}
