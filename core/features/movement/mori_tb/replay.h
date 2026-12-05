#pragma once
#include "command.h"
namespace mori::movement::texturebug
{
// Reuse the first frame's movement tape, but never replay old shooting/use
// events or button words over fresh player input on later command rebuilds.
inline void refresh_unowned(source_move::MoveBase_t &base,const source_move::MoveBase_t &now)
{
    constexpr std::uint64_t owned=0x618|4; // directional movement and duck
    for(int i=0;i<3;++i) {
        base.m_nButtons[i]=(base.m_nButtons[i]&owned)|(now.m_nButtons[i]&~owned);
        base.m_nButtonsPb[i]=(base.m_nButtonsPb[i]&owned)|(now.m_nButtonsPb[i]&~owned);
        base.m_flViewAngles[i]=now.m_flViewAngles[i];
    }
    base.m_bViewAngles=now.m_bViewAngles;base.m_bButtonsPb=now.m_bButtonsPb;
    base.m_nMouseDx=now.m_nMouseDx;base.m_nMouseDy=now.m_nMouseDy;
    for(auto &step:base.m_Steps) {
        if(step.GetButton()) {step.m_nButton=step.GetButton()&owned;if(!step.GetButton())step.m_bPressed=false;}
    }
    for(const auto &step:now.m_Steps) if(const auto unowned=step.GetButton()&~owned) {
        source_move::SubtickStepData_t event{};event.m_nButton=unowned;event.m_bPressed=step.m_bPressed;event.m_flWhen=step.m_flWhen;
        base.m_Steps.push_back(event);
    }
}
}
