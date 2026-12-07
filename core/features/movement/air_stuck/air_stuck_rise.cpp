#include "../risebug/rise_state.h"
#include "air_stuck.h"

using namespace RiseBugCore;

namespace AirStuckCore
{
void plan_air_stuck_rise(CUserCmd* cmd,const MovementInternal::PreState& pre,unsigned actor,movement::stuck::RiseProposal& out)
{
    static RiseBugState acquisition;
    static EdgeClimb acquisition_climb;
    static unsigned owner{},last_command{};
    if(owner!=actor || (cmd->CommandNumber!=last_command && cmd->CommandNumber!=last_command+1)) {
        acquisition={};acquisition_climb={};
    }
    owner=actor;last_command=cmd->CommandNumber;
    struct StateScope {
        RiseBugState saved=State;
        EdgeClimb climb=Climb;
        bool announced=Announced,active=RiseBugActive,texture=TextureBugActive,edge=EdgeBugActive,pixel=PixelSurfActive;
        ~StateScope(){State=saved;Climb=climb;Announced=announced;RiseBugActive=active;TextureBugActive=texture;EdgeBugActive=edge;PixelSurfActive=pixel;}
    } scope;
    State=acquisition;Climb=acquisition_climb;Announced=true;
    TextureBugActive=EdgeBugActive=PixelSurfActive=false;
    MovementInternal::RiseBug(cmd,pre);
    acquisition=State;acquisition_climb=Climb;
    if(!State.Active || !State.Run.Rising || !State.Tested.Ok || State.Tested.Landed) {
        out.reason="Rise planner found no native rising catch";return;
    }
    out.yaw=State.Move.Yaw;out.key=State.Move.Left;out.when=State.Cut;
    out.phase_yaw=TrickCore::WrapYaw(State.Move.Yaw+State.Move.CutTurn);
    out.normal={State.Run.NormalX,State.Run.NormalY};out.plane=State.Run.Face;
    out.origin={State.Tested.Origin.x,State.Tested.Origin.y,State.Tested.Origin.z};
    out.velocity={State.Tested.Velocity.x,State.Tested.Velocity.y,State.Tested.Velocity.z};
    out.jump_tick=State.Tested.JumpTick;
    out.valid=true;out.reason="Native rising catch proposed";
}
}
