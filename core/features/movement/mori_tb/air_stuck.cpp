// Mori solace_port/adapter.cpp: rise_budget, acquire_rise, acquire_head_stuck, head stuck publication (finish), on botox's
// risebug.cpp / head_surf.cpp, the real command and RunCommandTrial instead of Mori's shadow command + prediction::trial.
#include "../solace_plan.h"
#include "air_stuck.h"
#include <chrono>
#include <cmath>

namespace
{
struct RiseBudget
{
    bool active{},limited{};
    std::chrono::steady_clock::time_point started;
    double allowance{};
    unsigned trials{},steps{},traces{},max_trials{},max_steps{},max_traces{};
}rise_budget;
CUserCmd* head_stuck_command{};
unsigned head_stuck_number{};
bool head_stuck_published{};

// Mori HostScope: Pre + the solace settings the acquisition forces, the command as it came, the budget
struct HostScope
{
    CUserCmd* command;
    const SolacePort::CommandSave& saved_command;
    bool restore_command=true;
    MovementInternal::PreState pre=MovementInternal::Pre;
    bool rise=Variables::Misc::RiseBug,rise_key=Variables::Misc::RiseBugKey.Active,rise_visual=Variables::Misc::RiseBugVisualise;
    int rise_length=Variables::Misc::RiseBugMinLength;
    bool head=Variables::Misc::HeadSurf,head_key=Variables::Misc::HeadSurfKey.Active,head_visual=Variables::Misc::HeadSurfVisualise;
    bool head_lines=Variables::Misc::HeadSurfLines,reverse_brake=Variables::Misc::HeadSurfReverseBrake;
    HostScope(CUserCmd* cmd,const SolacePort::CommandSave& save):command(cmd),saved_command(save){}
    ~HostScope()
    {
        if(restore_command)saved_command.Restore(command);
        MovementInternal::Pre=pre;
        Variables::Misc::RiseBug=rise;Variables::Misc::RiseBugKey.Active=rise_key;Variables::Misc::RiseBugVisualise=rise_visual;
        Variables::Misc::RiseBugMinLength=rise_length;
        Variables::Misc::HeadSurf=head;Variables::Misc::HeadSurfKey.Active=head_key;Variables::Misc::HeadSurfVisualise=head_visual;
        Variables::Misc::HeadSurfLines=head_lines;Variables::Misc::HeadSurfReverseBrake=reverse_brake;
        rise_budget={};
    }
};

// Mori: pre from the command (Shadow::load) and the services' held buttons; TickBase stays botox's (the controller's tick base)
MovementInternal::PreState& CommandPre(CUserCmd* command,void* services)
{
    auto& pre=MovementInternal::Pre;const auto* base=command->CSGOUserCmd.BaseUserCmd;
    pre.ViewAngles=base->ViewAngles->Angle;pre.Buttons=command->ButtonState.Value;
    pre.BaseForward=base->ForwardMove;pre.BaseLeft=base->SideMove;pre.BaseYaw=pre.ViewAngles.y;
    const uint32_t buttons=SolacePort::Field("CPlayer_MovementServices","m_nButtons");
    pre.HeldBefore=buttons?SolacePort::Read<uint64_t>(reinterpret_cast<uintptr_t>(services),buttons+8,0):0;
    return pre;
}
bool CommandReady(CUserCmd* command)
{
    const auto* base=command?command->CSGOUserCmd.BaseUserCmd:nullptr;
    return base&&base->ViewAngles;
}
}

namespace MoriAirStuck
{
bool rise_acquisition_active(){return rise_budget.active;}
bool rise_acquisition_budget()
{
    if(!rise_budget.active)return true;
    const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-rise_budget.started).count();
    if(elapsed>=rise_budget.allowance)rise_budget.limited=true;
    return !rise_budget.limited;
}
bool head_acquisition_phase(bool entering)
{
    static RiseBudget saved;
    if(entering) {
        saved=rise_budget;
        rise_budget.max_trials=rise_budget.max_trials>8?rise_budget.max_trials-8:0;
        rise_budget.max_steps=rise_budget.max_steps>40?rise_budget.max_steps-40:0;
        rise_budget.max_traces=rise_budget.max_traces>80?rise_budget.max_traces-80:0;
        rise_budget.allowance*=.55;
        return false;
    } else {
        const bool acquisition_limited=rise_budget.limited;
        rise_budget.max_trials=saved.max_trials;rise_budget.max_steps=saved.max_steps;rise_budget.max_traces=saved.max_traces;rise_budget.allowance=saved.allowance;
        const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-rise_budget.started).count();
        rise_budget.limited=saved.limited||elapsed>=rise_budget.allowance||rise_budget.trials>=rise_budget.max_trials||
            rise_budget.steps>=rise_budget.max_steps||rise_budget.traces>=rise_budget.max_traces;
        return acquisition_limited;
    }
}
bool TakeTrace()
{
    if(!rise_budget.active)return true;
    if(!rise_acquisition_budget()||rise_budget.traces>=rise_budget.max_traces){rise_budget.limited=true;return false;}
    ++rise_budget.traces;return true;
}
bool Ready(){return RunCommandTrial::Ready()&&rise_acquisition_budget();}
int Run(CCSPlayerController* pController,C_CSPlayerPawn* pPawn,CUserCmd* pCommand,const std::vector<CUserCmd*>& before,int ticks,
    const std::function<bool(int)>& onTick,bool game)
{
    if(!rise_budget.active)return RunCommandTrial::Run(pController,pPawn,pCommand,before,ticks,onTick,game);
    if(!Ready()||ticks<1||ticks>128)return 0;
    if(rise_budget.trials>=rise_budget.max_trials){rise_budget.limited=true;return 0;}
    ++rise_budget.trials;
    // Mori takes step n before running it; botox's callback comes after a tick, so step n + 1 is taken in tick n's callback
    if(!rise_acquisition_budget()||rise_budget.steps>=rise_budget.max_steps){rise_budget.limited=true;return 0;}
    ++rise_budget.steps;
    bool cut=false;
    const int ran=RunCommandTrial::Run(pController,pPawn,pCommand,before,ticks,[&](int tick)->bool {
        if(onTick&&onTick(tick))return true;
        if(tick>=ticks)return false;
        if(!rise_acquisition_budget()||rise_budget.steps>=rise_budget.max_steps){rise_budget.limited=true;cut=true;return true;}
        ++rise_budget.steps;return false;
    },game);
    return cut?0:ran;
}
}

namespace mori::movement::solace_port
{
RiseProposal acquire_rise(CUserCmd* command,void* pawn,void* services,void* controller,unsigned actor,unsigned sequence,
                          double milliseconds,unsigned trials,unsigned steps,unsigned traces)
{
    RiseProposal out;
    if(!command||!pawn||!services||!controller||!std::isfinite(milliseconds)||milliseconds<=0||!trials||!steps||!traces||rise_budget.active)return out;
    const uint32_t jump_offset=SolacePort::Field("CCSPlayer_MovementServices","m_nLastJumpTick");
    if(!jump_offset){out.reason="Rise acquisition jump history unavailable";return out;}
    const int jump=SolacePort::Read<int>(reinterpret_cast<uintptr_t>(services),jump_offset,0);
    SolacePort::CommandSave candidate;
    if(!CommandReady(command)||!candidate.Save(command,command->CSGOUserCmd.BaseUserCmd->ViewAngles->Angle.y)){out.reason="Rise acquisition command unavailable";return out;}
    HostScope scope(command,candidate);
    auto& pre=CommandPre(command,services);
    Variables::Misc::RiseBug=Variables::Misc::RiseBugKey.Active=true;Variables::Misc::RiseBugVisualise=false;Variables::Misc::RiseBugMinLength=0;
    rise_budget={true,false,std::chrono::steady_clock::now(),milliseconds,0,0,0,trials,steps,traces};
    MoriAirStuck::plan_air_stuck_rise(command,pre,actor,out);
    out.limited=rise_budget.limited;out.trials=rise_budget.trials;out.steps=rise_budget.steps;out.traces=rise_budget.traces;
    out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-rise_budget.started).count();
    if(out.valid&&(out.jump_tick!=jump||out.fault))out.valid=false;
    if(out.fault)out.reason="Rise acquisition native restoration failed";
    else if(!out.valid&&out.limited)out.reason="Rise acquisition budget exhausted";
    return out;
}
bool head_stuck_retained(){return head_stuck_published;}
void reset_head_stuck(){head_stuck_published=false;MoriAirStuck::reset_air_stuck_head();}
void drop_head_stuck(){head_stuck_published=false;}
head_wallbug::Work acquire_head_stuck(CUserCmd* command,void* pawn,void* services,void* controller,unsigned actor,unsigned sequence,
                                     double milliseconds,unsigned trials,unsigned steps,unsigned traces)
{
    head_wallbug::Work out;out.requested=true;out.allowance=milliseconds;
    head_stuck_published=false;
    if(!command||!pawn||!services||!controller||!std::isfinite(milliseconds)||milliseconds<=0||!trials||!steps||!traces||rise_budget.active) {
        out.reason="HeadSurf Wallbug has no remaining shared search allowance";return out;
    }
    if(!SolacePort::Field("CCSPlayer_MovementServices","m_nLastJumpTick")||!SolacePort::Field("CCSPlayer_MovementServices","m_flDuckAmount")) {
        out.reason="HeadSurf Wallbug jump/posture fields unavailable";return out;
    }
    SolacePort::CommandSave candidate;
    if(!CommandReady(command)||!candidate.Save(command,command->CSGOUserCmd.BaseUserCmd->ViewAngles->Angle.y)){out.reason="HeadSurf Wallbug command unavailable";return out;}
    HostScope scope(command,candidate);
    auto& pre=CommandPre(command,services);
    Variables::Misc::HeadSurf=Variables::Misc::HeadSurfKey.Active=true;Variables::Misc::HeadSurfVisualise=Variables::Misc::HeadSurfLines=false;
    Variables::Misc::HeadSurfReverseBrake=true;
    rise_budget={true,false,std::chrono::steady_clock::now(),milliseconds,0,0,0,trials,steps,traces};
    MoriAirStuck::plan_air_stuck_head(command,pre,actor,out);
    if(out.owns&&!out.fault) {
        scope.restore_command=false;head_stuck_command=command;head_stuck_number=command->CommandNumber;head_stuck_published=true;
    }
    out.limited=rise_budget.limited;out.trials=rise_budget.trials;out.steps=rise_budget.steps;out.traces=rise_budget.traces;
    out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-rise_budget.started).count();
    if(out.fault){out.owns=false;out.reason="HeadSurf Wallbug native restoration failed";}
    else if(!out.owns&&out.limited)out.reason="HeadSurf Wallbug shared budget exhausted";
    return out;
}
bool finish_head_stuck(CUserCmd* command,bool& wrote)
{
    wrote=false;
    if(!head_stuck_published||!command||command!=head_stuck_command||command->CommandNumber!=head_stuck_number)return false;
    wrote=MoriAirStuck::write_air_stuck_head(command);
    if(!wrote)head_stuck_published=false;
    return true;
}
}
