#include "command_capture.h"
#include "../../../../../valve/structs/c_user_cmd.h"
#include <cmath>
#include <utility>

namespace mori::movement::pixelsurf::recovered
{
bool capture_command(const CBaseUserCmdPB &base,ButtonWords words,CommandFrame &result)
{
    const int size=base.SubtickMoves.nCurrentSize;
    if(!(base.HasBits&BASE_BITS_VIEWANGLES)||!base.ViewAngles||size<0||size>64)return false;
    if(size&&(!base.SubtickMoves.pRep||base.SubtickMoves.pRep->nAllocatedSize<size))return false;
    CommandFrame next;
    next.forward=base.ForwardMove;next.left=base.SideMove;next.up=base.UpMove;
    next.yaw=base.ViewAngles->Angle.y;next.pitch=base.ViewAngles->Angle.x;next.roll=base.ViewAngles->Angle.z;
    next.held=words.held;next.changed=words.changed;next.scroll=words.scroll;
    for(float value:{next.forward,next.left,next.up,next.yaw,next.pitch,next.roll})
        if(!std::isfinite(value))return false;
    for(int i=0;i<size;++i)
    {
        const CSubtickMoveStep *source=base.SubtickMoves.pRep->tElements[i];
        if(!source)return false;
        auto &step=next.steps[static_cast<unsigned>(i)];
        step.button=source->Buttons;step.pressed=source->Pressed;step.when=source->When;
        step.forward_delta=source->AnalogForwardDelta;step.left_delta=source->AnalogLeftDelta;
        step.yaw_delta=source->AnalogYawDelta;step.pitch_delta=source->AnalogPitchDelta;
        step.has_forward=(source->HasBits&MOVESTEP_BITS_ANALOG_FORWARD_DELTA)!=0;step.has_left=(source->HasBits&MOVESTEP_BITS_ANALOG_LEFT_DELTA)!=0;
        step.has_yaw=(source->HasBits&MOVESTEP_BITS_ANALOG_YAW_DELTA)!=0;step.has_pitch=(source->HasBits&MOVESTEP_BITS_ANALOG_PITCH_DELTA)!=0;
        if(!std::isfinite(step.when)||step.when<0||step.when>1)return false;
        for(float value:{step.forward_delta,step.left_delta,step.yaw_delta,step.pitch_delta})
            if(!std::isfinite(value))return false;
        next.indices[static_cast<unsigned>(i)]=i;
        ++next.count;
    }
    // BCCBD0's stable time ordering, retaining each original index.
    for(unsigned i=1;i<next.count;++i)
        for(unsigned j=i;j>0&&next.steps[j].when<next.steps[j-1].when;--j)
        {
            std::swap(next.steps[j],next.steps[j-1]);
            std::swap(next.indices[j],next.indices[j-1]);
        }
    result=next;
    return true;
}
} // namespace mori::movement::pixelsurf::recovered
