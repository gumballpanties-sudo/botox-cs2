// Mori source_movement/{adapter,common,command}.cpp + movement_shared velocity encoders, on botox infra.
#include "../solace_plan.h"
#include "../../prediction/run_command_trial.h"
#include "tb_host.h"
#include "yaw_diagnostics.h"
#include <cstdarg>
#include <climits>
#include <cstring>

namespace mori::movement
{
void DevLog(const char* format,...)
{
    char text[1024];
    va_list args;va_start(args,format);std::vsnprintf(text,sizeof(text),format,args);va_end(args);
    size_t n=std::strlen(text);
    while(n&&(text[n-1]=='\n'||text[n-1]=='\r'))text[--n]=0;
    MESSAGE_INFO("%s",text);
}
}

namespace
{
bool SafeCopy(const void* from,void* to,size_t size)
{
    __try{std::memcpy(to,from,size);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
CBaseUserCmdPB* BaseOf(const CUserCmd* cmd){return cmd?cmd->CSGOUserCmd.BaseUserCmd:nullptr;}
uint32_t& AngleBits(CMsgQAngle* angles){return *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(angles)+0x10);}
bool HasView(const CBaseUserCmdPB* base){return base&&(base->HasBits&BASE_BITS_VIEWANGLES)&&base->ViewAngles;}
bool HasButtonsPb(const CBaseUserCmdPB* base){return base&&(base->HasBits&BASE_BITS_BUTTONS)&&base->ButtonState;}
}

// velocity encoders + Quantize: mori_shared (shared_native.cpp / physics.cpp), shared with pixelsurf

namespace mori::movement::source_move
{
namespace
{
Host current;

template<class T> bool field(std::uintptr_t base,const char *type,const char *name,T &out)
{
    const uint32_t offset=SolacePort::Field(type,name);
    if(!base||!offset){current.sample.reason=name;return false;}
    out=*reinterpret_cast<const T*>(base+offset);return true;
}

// Mori prediction::State, read the way botox's solace ports read a trial's player (ReadAfter / BuildStart)
bool read_state(mori::prediction::State &s)
{
    const auto pawn=reinterpret_cast<std::uintptr_t>(current.pawn);
    const auto services=reinterpret_cast<std::uintptr_t>(current.movement);
    const auto controller=reinterpret_cast<std::uintptr_t>(current.controller);
    float origin[3];
    if(!RunCommandTrial::PredictedOrigin(static_cast<C_CSPlayerPawn*>(current.pawn),origin))return false;
    std::copy_n(origin,3,s.origin);std::copy_n(origin,3,s.networked_origin);
    Vector3D velocity,impulses;
    if(!field(pawn,"C_BaseEntity","m_vecAbsVelocity",velocity)||!field(pawn,"C_BaseEntity","m_fFlags",s.flags)||
       !field(pawn,"C_BaseEntity","m_hGroundEntity",s.ground)||!field(pawn,"C_BaseEntity","m_MoveType",s.move_type)||
       !field(pawn,"C_BaseEntity","m_nActualMoveType",s.actual_move_type)||
       !field(services,"CCSPlayer_MovementServices","m_flStamina",s.stamina)||
       !field(services,"CCSPlayer_MovementServices","m_flDuckAmount",s.duck)||
       !field(services,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",s.surface_friction)||
       !field(services,"CPlayer_MovementServices","m_vecLastMovementImpulses",impulses)||
       !field(controller,"CBasePlayerController","m_nTickBase",s.tick))return false;
    s.velocity[0]=velocity.x;s.velocity[1]=velocity.y;s.velocity[2]=velocity.z;
    s.last_movement_impulses[0]=impulses.x;s.last_movement_impulses[1]=impulses.y;s.last_movement_impulses[2]=impulses.z;
    const uint32_t net=SolacePort::Field("C_BaseEntity","m_vecVelocity");
    for(int i=0;i<3;++i)
    {
        s.networked_velocity[i]=net?*reinterpret_cast<const float*>(pawn+net+0x10+8*i):0.f;
        if(!std::isfinite(s.origin[i])||!std::isfinite(s.velocity[i]))return false;
    }
    return std::isfinite(s.stamina)&&std::isfinite(s.duck)&&std::isfinite(s.surface_friction)&&s.tick>=0&&s.tick<INT_MAX;
}

bool collect(CUserCmd *cmd)
{
    if(!RunCommandTrial::Ready()||RunCommandTrial::Running()){current.sample.reason="Native prediction unavailable";return false;}
    current.airaccelerate=ConVarFloat("sv_airaccelerate",12);current.airmaxwish=ConVarFloat("sv_air_max_wishspeed",30);
    current.standable=ConVarFloat("sv_standable_normal",.7f);current.gravity=ConVarFloat("sv_gravity",800);
    {
        CConVar* subtick=Interfaces::pConVar?Interfaces::pConVar->GetConVar("sv_subtick_movement_view_angles"):nullptr;
        current.subtick=subtick?subtick->value.i1:true;
    }
    const auto pawn=reinterpret_cast<std::uintptr_t>(current.pawn);
    const auto services=reinterpret_cast<std::uintptr_t>(current.movement);
    const uint32_t collision=SolacePort::Field("C_BaseModelEntity","m_Collision");
    Vector3D mins,maxs;
    if(!collision||!field(pawn+collision,"CCollisionProperty","m_vecMins",mins)||
       !field(pawn+collision,"CCollisionProperty","m_vecMaxs",maxs)||
       !field(services,"CPlayer_MovementServices","m_flMaxspeed",current.maxspeed)||
       !field(services,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",current.friction)||
       !field(pawn,"C_BaseEntity","m_flActualGravityScale",current.gravity_scale)||
       !field(pawn,"C_BaseEntity","m_nActualMoveType",current.move_type))return false;
    current.mins={mins.x,mins.y,mins.z};current.maxs={maxs.x,maxs.y,maxs.z};
    for(float v:{current.maxspeed,current.friction,current.airaccelerate,current.airmaxwish,current.standable,current.gravity,current.gravity_scale,
        current.mins.m_x,current.mins.m_y,current.mins.m_z,current.maxs.m_x,current.maxs.m_y,current.maxs.m_z})
        if(!std::isfinite(v)){current.sample.reason="Nonfinite native movement field";return false;}
    if(!current.subtick&&current.config.silent){current.sample.reason="Server disabled subtick movement view angles";return false;}
    if(HasView(BaseOf(cmd)))current.camera_yaw=BaseOf(cmd)->ViewAngles->Angle.y;
    else {Vector3D angles;if(!field(pawn,"C_CSPlayerPawn","m_angEyeAngles",angles))return false;current.camera_yaw=angles.y;}
    bool read=false;
    const bool started=RunCommandTrial::CommandStart(current.controller,static_cast<C_CSPlayerPawn*>(current.pawn),cmd,[&]{read=read_state(current.root);});
    if(!started||!read||!RunCommandTrial::Unpredicted(current.controller,static_cast<C_CSPlayerPawn*>(current.pawn),cmd,current.before))
    {current.sample.reason="Native command starting state unavailable";return false;}
    current.sample.settings=current.config;
    std::copy_n(current.root.origin,3,current.sample.root);std::copy_n(current.root.velocity,3,current.sample.root_velocity);
    return true;
}
}

Host &host(){return current;}

bool reference(CUserCmd *cmd,void *pawn,void *movement,void *controller,unsigned actor,unsigned sequence,
               bool silent,const std::function<bool()> &callback,Diagnostics &out)
{
    const auto start=std::chrono::steady_clock::now();
    const Host saved=current;
    bool owns=false;
    current={};current.fault=saved.fault;
    current.command=cmd;current.pawn=pawn;current.movement=movement;current.controller=static_cast<CCSPlayerController *>(controller);
    current.actor=actor;current.sequence=sequence;current.sample.sequence=sequence;current.sample.reason="No nearby texture seam";
    current.config.silent=silent;
    if(!cmd||!BaseOf(cmd)||!pawn||!movement||!controller)current.sample.reason="Missing movement context";
    else if(current.fault)current.sample.reason="Native rollback failed; reload required";
    else if(collect(cmd))
    {
        current.enabled=true;
        const MoveBase_t guard=CaptureMove(cmd);
        if(!current.operation_failed)
        {
            try{owns=callback()&&!current.operation_failed&&!current.fault;}
            catch(...){current.operation_failed=true;current.sample.reason="Texturebug command preparation failed";}
            if(owns)current.sample.reason="Texturebug command";
            else
            {
                const bool failed=current.operation_failed;current.operation_failed=false;
                RestoreMove(cmd,guard);
                if(current.operation_failed)current.fault=true;
                current.operation_failed|=failed;
            }
        }
        else current.sample.reason="Invalid command event storage";
    }
    current.sample.fault=current.fault;current.sample.owns=owns;
    current.sample.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();out=current.sample;
    const bool fault=current.fault;current=saved;current.fault|=fault;return owns;
}
MovementServices *PawnMovement(C_CSPlayerPawn *p){static MovementServices service;return p&&current.movement?&service:nullptr;}
Vector3 PawnOrigin(C_CSPlayerPawn *){const auto &s=current.simulating?current.predicted:current.root;return {s.origin[0],s.origin[1],s.origin[2]};}
Vector3 PawnVelocity(C_CSPlayerPawn *){const auto &s=current.simulating?current.predicted:current.root;return {s.velocity[0],s.velocity[1],s.velocity[2]};}
unsigned PawnFlags(C_CSPlayerPawn *){return (current.simulating?current.predicted:current.root).flags;}
unsigned char PawnMoveType(C_CSPlayerPawn *){return current.move_type;}
Vector3 CL_Prediction::GetStartOrigin()const{return {current.root.origin[0],current.root.origin[1],current.root.origin[2]};}
Vector3 CL_Prediction::GetStartVelocity()const{return {current.root.velocity[0],current.root.velocity[1],current.root.velocity[2]};}
bool CL_Prediction::ReadCmdMove(C_CSPlayerPawn *,float &a,float &b)
{
    const auto services=reinterpret_cast<std::uintptr_t>(current.movement);
    return field(services,"CPlayer_MovementServices","m_flCmdForwardMove",a)&&field(services,"CPlayer_MovementServices","m_flCmdLeftMove",b);
}
// Mori prediction::trial: before(n) writes tick n's input, the native tick runs, after(n) reads it. botox RunCommandTrial::Run
// re-reads the command every tick, so before(n + 1) runs at the end of tick n's callback. The command and every player
// field are put back after the trial (Run's snapshot + the captured command).
bool CL_Prediction::Simulate(CCSPlayerController *controller,C_CSPlayerPawn *pawn,CUserCmd *cmd,int ticks,
    const std::function<bool(int)> &before,const std::function<bool(int)> &after,bool candidate_rejection)
{
    if(!cmd||current.operation_failed||current.fault||ticks<1||ticks>int(prediction::max_trial_ticks))return false;
    const MoveBase_t saved=CaptureMove(cmd);
    if(current.operation_failed){current.sample.reason="Native rollback storage unavailable";return false;}
    ++current.sample.branches;
    bool stepFailed=false,sessionFailed=false,threw=false;
    try
    {
        current.simulating=false;
        if(!before(0)&&!current.operation_failed)
        {
            bool stopped=false;
            const int ran=RunCommandTrial::Run(controller,pawn,cmd,current.before,ticks,[&](int tick) -> bool
            {
                const int n=tick-1;
                if(!read_state(current.predicted)){stepFailed=true;return true;}
                ++current.sample.steps;current.simulating=true;
                const bool stop=after(n);current.simulating=false;
                if(stop||n+1>=ticks){stopped=true;return true;}
                current.simulating=true;
                if(current.operation_failed||before(n+1)){stopped=true;return true;}
                return false;
            });
            if(ran==0)sessionFailed=true;
            else if(!stopped&&!stepFailed)stepFailed=true;
        }
    }
    catch(...){threw=true;}
    current.simulating=false;
    const bool prepared=current.operation_failed;current.operation_failed=false;
    RestoreMove(cmd,saved);
    const bool command_ok=!current.operation_failed;
    current.operation_failed=prepared;
    if(!command_ok)current.fault=true;
    const bool ok=!threw&&!stepFailed&&!sessionFailed&&!current.operation_failed;
    if(!ok)
    {
        if(sessionFailed)current.sample.native_message="botox RunCommandTrial ran no tick";
        if(candidate_rejection&&!threw&&!sessionFailed&&command_ok&&!current.operation_failed&&!current.fault)
        {
            ++current.sample.candidate_rejections;return false;
        }
    }
    if(!ok||!command_ok)
    {
        const bool prepared_failure=current.operation_failed;
        current.operation_failed=true;
        if(current.fault)current.sample.reason="Native rollback failed; reload required";
        else if(!prepared_failure)current.sample.reason="Native prediction branch unavailable";
        return false;
    }
    return true;
}
bool CL_Prediction::Repredict(CCSPlayerController *controller,C_CSPlayerPawn *pawn,CUserCmd *cmd)
{
    return Simulate(controller,pawn,cmd,1,[](int){return false;},[](int){return true;});
}
CL_Prediction *GetCL_Prediction(){static CL_Prediction value;return &value;}
CL_MoveVars *GetCL_MoveVars(){static CL_MoveVars value;return &value;}
CommandNumber *GetCL_Command(){static CommandNumber value;return &value;}

float CmdViewYaw(const CUserCmd* cmd,float fallback)
{
    const auto* base=BaseOf(cmd);
    return HasView(base)?base->ViewAngles->Angle.y:fallback;
}
std::uint64_t CmdButtons(const CUserCmd* cmd){return cmd?cmd->ButtonState.Value:0;}

// ---- subtick steps on botox's raw repeated field ----
std::vector<SubtickStepData_t> CL_SubtickMove::Read(CUserCmd *cmd){return cmd?ReadFrom(BaseOf(cmd)):std::vector<SubtickStepData_t>{};}
std::vector<SubtickStepData_t> CL_SubtickMove::ReadFrom(const CBaseUserCmdPB *base)
{
    std::vector<SubtickStepData_t> result;if(!base)return result;
    const auto& moves=base->SubtickMoves;
    if(moves.nCurrentSize>64||moves.nCurrentSize<0||(moves.nCurrentSize&&(!moves.pRep||moves.nCurrentSize>moves.pRep->nAllocatedSize)))
    {current.operation_failed=true;return result;}
    result.reserve(moves.nCurrentSize);
    for(int i=0;i<moves.nCurrentSize;++i)
    {
        const CSubtickMoveStep* p=moves.pRep->tElements[i];
        if(!p){current.operation_failed=true;result.clear();return result;}
        SubtickStepData_t v;const uint32_t bits=p->HasBits;
        if(bits&MOVESTEP_BITS_BUTTON)v.m_nButton=p->Buttons;if(bits&MOVESTEP_BITS_PRESSED)v.m_bPressed=p->Pressed;
        if(bits&MOVESTEP_BITS_WHEN)v.m_flWhen=p->When;
        if(bits&MOVESTEP_BITS_ANALOG_FORWARD_DELTA)v.m_flForwardDelta=p->AnalogForwardDelta;
        if(bits&MOVESTEP_BITS_ANALOG_LEFT_DELTA)v.m_flLeftDelta=p->AnalogLeftDelta;
        if(bits&MOVESTEP_BITS_ANALOG_PITCH_DELTA)v.m_flPitchDelta=p->AnalogPitchDelta;
        if(bits&MOVESTEP_BITS_ANALOG_YAW_DELTA)v.m_flYawDelta=p->AnalogYawDelta;
        result.push_back(v);
    }
    return result;
}
bool CL_SubtickMove::Write(CUserCmd *cmd,const std::vector<SubtickStepData_t> &steps)
{
    auto* base=BaseOf(cmd);
    if(!base||steps.size()>32){current.operation_failed=true;current.sample.reason="Native subtick event limit reached";return false;}
    auto& moves=base->SubtickMoves;const int old=moves.nCurrentSize;
    if(old<0||old>64){current.operation_failed=true;return false;}
    while(moves.nCurrentSize<int(steps.size()))
    {
        const int size=moves.nCurrentSize;
        if(!CmdButtons::AcquireSubtickStep(cmd)||moves.nCurrentSize!=size+1)
        {moves.nCurrentSize=old;current.operation_failed=true;current.sample.reason="Native subtick allocation failed";return false;}
    }
    moves.nCurrentSize=int(steps.size());
    for(int i=0;i<int(steps.size());++i)
    {
        CSubtickMoveStep* p=moves.pRep?moves.pRep->tElements[i]:nullptr;
        if(!p){current.operation_failed=true;current.sample.reason="Native subtick allocation failed";return false;}
        const auto &v=steps[i];
        uint32_t bits=p->HasBits&~0x7fu;
        p->Buttons=v.m_nButton.value_or(0);if(v.m_nButton)bits|=MOVESTEP_BITS_BUTTON;
        p->Pressed=v.m_bPressed.value_or(false);if(v.m_bPressed)bits|=MOVESTEP_BITS_PRESSED;
        p->When=v.m_flWhen.value_or(0.f);if(v.m_flWhen)bits|=MOVESTEP_BITS_WHEN;
        p->AnalogForwardDelta=v.m_flForwardDelta.value_or(0.f);if(v.m_flForwardDelta)bits|=MOVESTEP_BITS_ANALOG_FORWARD_DELTA;
        p->AnalogLeftDelta=v.m_flLeftDelta.value_or(0.f);if(v.m_flLeftDelta)bits|=MOVESTEP_BITS_ANALOG_LEFT_DELTA;
        p->AnalogPitchDelta=v.m_flPitchDelta.value_or(0.f);if(v.m_flPitchDelta)bits|=MOVESTEP_BITS_ANALOG_PITCH_DELTA;
        p->AnalogYawDelta=v.m_flYawDelta.value_or(0.f);if(v.m_flYawDelta)bits|=MOVESTEP_BITS_ANALOG_YAW_DELTA;
        p->HasBits=bits;
    }
    return true;
}
CL_SubtickMove *GetCL_SubtickMove(){static CL_SubtickMove value;return &value;}

// ---- Mori command.cpp: CaptureMove / RestoreMove / WriteMove (protobuf calls -> raw struct + has bits) ----
static constexpr uint64_t MOVE_KEYS = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;

static auto NormalizeYaw( float flYaw ) -> float
{
	if ( !std::isfinite( flYaw ) )
		return 0.0f;

	flYaw = std::fmod( flYaw , 360.0f );
	if ( flYaw > 180.0f ) flYaw -= 360.0f;
	if ( flYaw < -180.0f ) flYaw += 360.0f;
	return flYaw;
}

// Perfect silent over the steps: false leaves them as they were
static auto PerfectSilent( std::vector<SubtickStepData_t>& Steps , float flFrom , float flTo ) -> bool
{
	if ( !GetCL_MoveVars()->SubtickViewAngles() )
		return false;

	if ( Steps.empty() || Steps[0].GetButton() != 0 || Steps[0].GetWhen() > 0.0f )
		return false;

	// The change , exact: the camera yaw plus it is the movement yaw in floats
	const float flTarget = flFrom + NormalizeYaw( flTo - flFrom );
	float flDelta = flTarget - flFrom;
	for ( int i = 0; i < 8 && flFrom + flDelta != flTarget; ++i )
		flDelta = std::nextafter( flDelta , flTarget > flFrom + flDelta ? INFINITY : -INFINITY );

	if ( flDelta != 0.0f )
	{
		// A blank step closes the command
		const SubtickStepData_t& Last = Steps.back();
		const bool bReuse = Steps.size() > 1 && Last.GetButton() == 0 && Last.GetWhen() >= 1.0f && Last.m_flForwardDelta.value_or( 0.0f ) == 0.0f &&
		                    Last.m_flLeftDelta.value_or( 0.0f ) == 0.0f;
		if ( !bReuse )
			Steps.emplace_back();

		SubtickStepData_t& Closing = Steps.back();
		Closing.m_nButton = 0;
		Closing.m_bPressed = false;
		Closing.m_flWhen = 1.0f;
		Closing.m_flForwardDelta = 0.0f;
		Closing.m_flLeftDelta = 0.0f;
	}

	for ( auto& Step : Steps )
		Step.m_flYawDelta = 0.0f;

	Steps[0].m_flYawDelta = flDelta;
	return true;
}

auto CaptureMove( CUserCmd* pUserCmd ) -> MoveBase_t
{
	MoveBase_t Base{};
	if ( !pUserCmd )
		return Base;

	Base.m_Steps = GetCL_SubtickMove()->Read( pUserCmd );
	Base.m_nButtons[0] = pUserCmd->ButtonState.Value;
	Base.m_nButtons[1] = pUserCmd->ButtonState.ValueChanged;
	Base.m_nButtons[2] = pUserCmd->ButtonState.ValueScroll;

	const CBaseUserCmdPB* Cmd = BaseOf( pUserCmd );
	if ( !Cmd )
		return Base;

	Base.m_bButtonsPb = HasButtonsPb( Cmd );
	if ( Base.m_bButtonsPb )
	{
		Base.m_nButtonsPb[0] = Cmd->ButtonState->ButtonPressed;
		Base.m_nButtonsPb[1] = Cmd->ButtonState->ButtonChanged;
		Base.m_nButtonsPb[2] = Cmd->ButtonState->ButtonScroll;
	}

	if ( Cmd->HasBits & BASE_BITS_FORWARDMOVE ) Base.m_flForward = Cmd->ForwardMove;
	if ( Cmd->HasBits & BASE_BITS_LEFTMOVE ) Base.m_flLeft = Cmd->SideMove;
	if ( Cmd->HasBits & BASE_BITS_MOUSEDX ) Base.m_nMouseDx = Cmd->MouseDX;
	if ( Cmd->HasBits & BASE_BITS_MOUSEDY ) Base.m_nMouseDy = Cmd->MouseDY;

	Base.m_bViewAngles = HasView( Cmd );
	if ( Base.m_bViewAngles )
	{
		Base.m_flViewAngles[0] = Cmd->ViewAngles->Angle.x;
		Base.m_flViewAngles[1] = Cmd->ViewAngles->Angle.y;
		Base.m_flViewAngles[2] = Cmd->ViewAngles->Angle.z;
	}

	return Base;
}

auto RestoreMove( CUserCmd* pUserCmd , const MoveBase_t& Base ) -> void
{
	CBaseUserCmdPB* pBase = BaseOf( pUserCmd );
	if ( !pBase )
		return;

	GetCL_SubtickMove()->Write( pUserCmd , Base.m_Steps );

	pUserCmd->ButtonState.Value = Base.m_nButtons[0];
	pUserCmd->ButtonState.ValueChanged = Base.m_nButtons[1];
	pUserCmd->ButtonState.ValueScroll = Base.m_nButtons[2];

	if ( Base.m_bButtonsPb && pBase->ButtonState )
	{
		pBase->SetBits( BASE_BITS_BUTTONS );
		pBase->ButtonState->SetBits( BUTTON_STATE_PB_BITS_BUTTONSTATE1 | BUTTON_STATE_PB_BITS_BUTTONSTATE2 | BUTTON_STATE_PB_BITS_BUTTONSTATE3 );
		pBase->ButtonState->ButtonPressed = Base.m_nButtonsPb[0];
		pBase->ButtonState->ButtonChanged = Base.m_nButtonsPb[1];
		pBase->ButtonState->ButtonScroll = Base.m_nButtonsPb[2];
	}
	else
	{
		pBase->ClearBits( BASE_BITS_BUTTONS );
		if ( pBase->ButtonState )
		{
			pBase->ButtonState->ClearBits( BUTTON_STATE_PB_BITS_BUTTONSTATE1 | BUTTON_STATE_PB_BITS_BUTTONSTATE2 | BUTTON_STATE_PB_BITS_BUTTONSTATE3 );
			pBase->ButtonState->ButtonPressed = pBase->ButtonState->ButtonChanged = pBase->ButtonState->ButtonScroll = 0;
		}
	}

	if ( Base.m_flForward ) { pBase->SetBits( BASE_BITS_FORWARDMOVE ); pBase->ForwardMove = *Base.m_flForward; } else { pBase->ClearBits( BASE_BITS_FORWARDMOVE ); pBase->ForwardMove = 0.f; }
	if ( Base.m_flLeft ) { pBase->SetBits( BASE_BITS_LEFTMOVE ); pBase->SideMove = *Base.m_flLeft; } else { pBase->ClearBits( BASE_BITS_LEFTMOVE ); pBase->SideMove = 0.f; }
	if ( Base.m_nMouseDx ) { pBase->SetBits( BASE_BITS_MOUSEDX ); pBase->MouseDX = *Base.m_nMouseDx; } else { pBase->ClearBits( BASE_BITS_MOUSEDX ); pBase->MouseDX = 0; }
	if ( Base.m_nMouseDy ) { pBase->SetBits( BASE_BITS_MOUSEDY ); pBase->MouseDY = *Base.m_nMouseDy; } else { pBase->ClearBits( BASE_BITS_MOUSEDY ); pBase->MouseDY = 0; }

	if ( Base.m_bViewAngles && pBase->ViewAngles )
	{
		pBase->SetBits( BASE_BITS_VIEWANGLES );
		AngleBits( pBase->ViewAngles ) |= 7;
		pBase->ViewAngles->Angle.x = Base.m_flViewAngles[0];
		pBase->ViewAngles->Angle.y = Base.m_flViewAngles[1];
		pBase->ViewAngles->Angle.z = Base.m_flViewAngles[2];
	}
	else
	{
		pBase->ClearBits( BASE_BITS_VIEWANGLES );
		if ( pBase->ViewAngles )
		{
			AngleBits( pBase->ViewAngles ) &= ~7u;
			pBase->ViewAngles->Angle = Vector3D( 0.f , 0.f , 0.f );
		}
	}
}

auto WriteMove( CUserCmd* pUserCmd , const MoveBase_t& Base , const MoveWrite_t& Move ) -> bool
{
	CBaseUserCmdPB* pBase = BaseOf( pUserCmd );
	if ( !pBase )
		return false;

	std::vector<SubtickStepData_t> Steps = Base.m_Steps;
	const uint64_t nOwned = Move.m_nOwnedKeys;

	// 0x1801eb8d0: the command attacks ( attack held , an attack / attack2 step )
	bool bAttack = ( Base.m_nButtons[0] & IN_ATTACK ) != 0;
	for ( const auto& Step : Steps )
		bAttack = bAttack || ( Step.GetButton() & ( IN_ATTACK | IN_SECOND_ATTACK ) ) != 0;

	for ( auto& Step : Steps )
	{
		if ( Step.m_nButton )
			Step.m_nButton = Step.GetButton() & ~nOwned;

		Step.m_flForwardDelta = 0.0f;
		Step.m_flLeftDelta = 0.0f;

		if ( Move.m_bClearViewDeltas )
		{
			Step.m_flPitchDelta = 0.0f;
			Step.m_flYawDelta = 0.0f;
		}
		else if ( Move.m_bAttackKeepsView && !bAttack && Step.m_flYawDelta.value_or( 0.0f ) != 0.0f )
		{
			Step.m_flYawDelta = 0.0f;
		}
	}

	// The analog step: the first one without a button at the start , moved to the front
	size_t nAnalog = Steps.size();
	for ( size_t i = 0; i < Steps.size(); ++i )
	{
		if ( Steps[i].GetButton() == 0 && Steps[i].GetWhen() <= 0.0f )
		{
			nAnalog = i;
			break;
		}
	}

	if ( nAnalog == Steps.size() )
	{
		SubtickStepData_t Step{};
		Step.m_nButton = 0;
		Step.m_bPressed = false;
		Step.m_flWhen = 0.0f;
		Steps.push_back( Step );
	}

	auto KeysOf = []( float flForward , float flLeft ) -> uint64_t
	{
		uint64_t nKeys = 0;
		if ( flForward > 0.0f )
			nKeys |= IN_FORWARD;
		else if ( flForward < 0.0f )
			nKeys |= IN_BACK;
		if ( flLeft > 0.0f )
			nKeys |= IN_MOVELEFT;
		else if ( flLeft < 0.0f )
			nKeys |= IN_MOVERIGHT;
		return nKeys;
	};

	Steps[nAnalog].m_flForwardDelta = Move.m_flForward - Move.m_flOpeningForward;
	Steps[nAnalog].m_flLeftDelta = Move.m_flLeft - Move.m_flOpeningLeft;
	std::rotate( Steps.begin() , Steps.begin() + static_cast<std::ptrdiff_t>( nAnalog ) , Steps.begin() + static_cast<std::ptrdiff_t>( nAnalog ) + 1 );

	// Held keys , the changed ones , no scroll of them
	const uint64_t nOld = Base.m_nButtons[0];
	const uint64_t nNew = ( nOld & ~nOwned ) | ( Move.m_nHeldKeys & nOwned ) | KeysOf( Move.m_flForward , Move.m_flLeft );

	pUserCmd->ButtonState.Value = nNew;
	pUserCmd->ButtonState.ValueChanged = Base.m_nButtons[1] | ( ( nOld ^ nNew ) & nOwned );
	pUserCmd->ButtonState.ValueScroll = Base.m_nButtons[2] & ~nOwned;

	pUserCmd->CSGOUserCmd.SetBits( CSGOUSERCMD_BITS_BASE );
	if ( pBase->ButtonState )
	{
		pBase->SetBits( BASE_BITS_BUTTONS );
		pBase->ButtonState->SetBits( BUTTON_STATE_PB_BITS_BUTTONSTATE1 | BUTTON_STATE_PB_BITS_BUTTONSTATE2 | BUTTON_STATE_PB_BITS_BUTTONSTATE3 );
		pBase->ButtonState->ButtonPressed = pUserCmd->ButtonState.Value;
		pBase->ButtonState->ButtonChanged = pUserCmd->ButtonState.ValueChanged;
		pBase->ButtonState->ButtonScroll = pUserCmd->ButtonState.ValueScroll;
	}

	// Mouse deltas stay as the player made them: neither writer of theirs touches them
	pBase->SetBits( BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE );
	pBase->ForwardMove = Move.m_flForward;
	pBase->SideMove = Move.m_flLeft;

	// The view: the movement yaw , or the camera one with the turn in the steps
	bool bPerfect = false;
	float flViewYaw = NormalizeYaw( Move.m_flYaw );

	bool bAttackAfter = ( nNew & IN_ATTACK ) != 0;
	for ( const auto& Step : Steps )
		bAttackAfter = bAttackAfter || ( Step.GetButton() & ( IN_ATTACK | IN_SECOND_ATTACK ) ) != 0;

	if ( Move.m_bSilent && !( Move.m_bAttackKeepsView && bAttackAfter ) )
	{
		if ( Move.m_bIdleCamera && Move.m_flForward == 0.0f && Move.m_flLeft == 0.0f )
			flViewYaw = Move.m_flCameraYaw; // no move: nothing to turn
		else if ( PerfectSilent( Steps , Move.m_flCameraYaw , Move.m_flYaw ) )
		{
			flViewYaw = Move.m_flCameraYaw;
			bPerfect = true;
		}
	}

	const MoveStrafe_t& Strafe = Move.m_Strafe;
	if ( Strafe.IsActive() )
	{
		auto StepAt = [&]( float flWhen ) -> void
		{
			for ( size_t i = 1; i < Steps.size(); ++i )
			{
				if ( Steps[i].GetButton() == 0 && Steps[i].GetWhen() == flWhen )
					return;
			}

			size_t nAt = 1;
			while ( nAt < Steps.size() && Steps[nAt].GetWhen() <= flWhen )
				++nAt;

			SubtickStepData_t Step{};
			Step.m_nButton = 0;
			Step.m_bPressed = false;
			Step.m_flWhen = flWhen;
			Step.m_flForwardDelta = 0.0f;
			Step.m_flLeftDelta = 0.0f;
			Step.m_flPitchDelta = 0.0f;
			Step.m_flYawDelta = 0.0f;
			Steps.insert( Steps.begin() + static_cast<std::ptrdiff_t>( nAt ) , Step );
		};

		for ( int i = 0; i < Strafe.m_nKeys; ++i )
		{
			if ( Strafe.m_Keys[i].m_flWhen > 0.0f )
				StepAt( Strafe.m_Keys[i].m_flWhen );
		}
		StepAt( 1.0f );

		const float flStart = Strafe.m_Keys[0].m_flWhen;
		for ( size_t i = 1; i < Steps.size(); ++i )
		{
			if ( Steps[i].GetWhen() > flStart )
				Steps[i].m_flYawDelta = 0.0f;
		}

		float flYaw = Move.m_flYaw;
		for ( int k = 0; k < Strafe.m_nKeys; ++k )
		{
			const float flPhaseYaw = Strafe.m_Keys[k].m_flYaw;
			for ( size_t i = 1; i < Steps.size(); ++i )
			{
				if ( Steps[i].GetWhen() > Strafe.m_Keys[k].m_flWhen )
				{
					Steps[i].m_flYawDelta = Steps[i].m_flYawDelta.value_or( 0.0f ) + NormalizeYaw( flPhaseYaw - flYaw );
					break;
				}
			}

			flYaw = flPhaseYaw;
		}
	}

	GetCL_SubtickMove()->Write( pUserCmd , Steps );

	// Only the yaw of the command view , pitch and roll stay the player's ( 0x180378be0 )
	if ( HasView( pBase ) )
	{
		AngleBits( pBase->ViewAngles ) |= 2;
		pBase->ViewAngles->Angle.y = flViewYaw;
	}

	return bPerfect;
}

// ---- Mori common.cpp: SolaceMove ----
namespace SolaceMove
{
namespace {unsigned command{};int remaining=1500;bool have_command{};}
void BeginCommand(uint32_t n)
{if(!have_command||command!=n){command=n;remaining=1500;have_command=true;}}
bool TakeTrace(int n)
{
    if(n<=0)return true;
    if(remaining-n<24)return false;
    remaining-=n;host().sample.traces+=n;return true;
}
int TracesLeft(){return (std::max)(remaining,24)-24;}
Hull_t ReadHull(C_CSPlayerPawn *)
{
    Hull_t h;Vector3 a,b;const bool read=GetCL_Prediction()->GetPreHull(a,b);
    const float height=read&&b.m_z<63?54.f:72.f;
    const bool standard=read&&std::fabs(a.m_x+16)<.01f&&std::fabs(a.m_y+16)<.01f&&std::fabs(a.m_z)<.01f&&
        std::fabs(b.m_x-16)<.01f&&std::fabs(b.m_y-16)<.01f&&std::fabs(b.m_z-height)<.01f;
    h.m_vecMins=standard?a:Vector3(-16,-16,0);h.m_vecMaxs=standard?b:Vector3(16,16,height);
    h.m_flExtX=(std::max)(std::fabs(h.m_vecMins.m_x),std::fabs(h.m_vecMaxs.m_x));
    h.m_flExtY=(std::max)(std::fabs(h.m_vecMins.m_y),std::fabs(h.m_vecMaxs.m_y));return h;
}
void Trace(const Vector3 &a,const Vector3 &b,const Vector3 &mins,const Vector3 &maxs,CGameTrace &out)
{
    out={};out.flFraction=1;
    ::CGameTrace trace{};
    if(!SolacePort::TraceHull("texturebug",Vector3D(a.m_x,a.m_y,a.m_z),Vector3D(b.m_x,b.m_y,b.m_z),
        Vector3D(mins.m_x,mins.m_y,mins.m_z),Vector3D(maxs.m_x,maxs.m_y,maxs.m_z),trace))
    {host().operation_failed=true;host().sample.reason="Native movement trace unavailable";return;}
    out.flFraction=trace.Fraction;out.bStartSolid=SolacePort::StartSolid(trace);
    out.vecNormal={trace.Normal.x,trace.Normal.y,trace.Normal.z};out.vecEnd={trace.End.x,trace.End.y,trace.End.z};
}
bool IsHit(const CGameTrace &t)
{return !t.bStartSolid&&std::isfinite(t.flFraction)&&t.flFraction>=0&&t.flFraction<1&&
    std::isfinite(t.vecNormal.m_x)&&std::isfinite(t.vecNormal.m_y)&&std::isfinite(t.vecNormal.m_z);}
float Sane(float v,float fallback){return std::isnormal(v)&&v>0?v:fallback;}
float StandableNormal(){const float v=GetCL_MoveVars()->StandableNormal();return std::isfinite(v)&&v>=.1f&&v<=1?v:.7f;}
float Gravity(C_CSPlayerPawn *){const auto v=host().gravity*host().gravity_scale;return std::isfinite(v)&&v>=1?v:800.f;}
float NormalizeYaw(float v)
{if(!std::isfinite(v))return 0;v=std::fmod(v,360.f);if(v>180)v-=360;if(v< -180)v+=360;return v;}
}
}

// ---- yaw_diagnostics.h capture_yaw on botox's raw command ----
namespace mori::movement::texturebug
{
YawTape capture_yaw(const CUserCmd* cmd)
{
    YawTape t;
    const CBaseUserCmdPB* b=BaseOf(cmd);
    if(!b)return t;
    t.present=true;t.has_view=HasView(b);
    if(b->ViewAngles){t.view=b->ViewAngles->Angle.y;t.pitch=b->ViewAngles->Angle.x;}
    t.forward=(b->HasBits&BASE_BITS_FORWARDMOVE)?b->ForwardMove:0.f;t.left=(b->HasBits&BASE_BITS_LEFTMOVE)?b->SideMove:0.f;
    t.mouse_x=(b->HasBits&BASE_BITS_MOUSEDX)?b->MouseDX:0;t.mouse_y=(b->HasBits&BASE_BITS_MOUSEDY)?b->MouseDY:0;
    t.buttons={cmd->ButtonState.Value,cmd->ButtonState.ValueChanged,cmd->ButtonState.ValueScroll};
    t.total=b->SubtickMoves.pRep?b->SubtickMoves.nCurrentSize:0;t.count=(std::min)(t.total,int(t.steps.size()));t.truncated=t.total>t.count;
    t.opening_sum=t.end_sum=t.view;
    t.finite=std::isfinite(t.view)&&std::isfinite(t.pitch)&&std::isfinite(t.forward)&&std::isfinite(t.left);
    float last=-1;
    for(int i=0;i<t.count;++i) {
        const CSubtickMoveStep* s=b->SubtickMoves.pRep->tElements[i];
        if(!s){t.count=i;t.truncated=true;break;}
        const uint32_t bits=s->HasBits;
        auto& d=t.steps[i];
        d={(bits&MOVESTEP_BITS_WHEN)?s->When:0.f,(bits&MOVESTEP_BITS_ANALOG_YAW_DELTA)?s->AnalogYawDelta:0.f,
            (bits&MOVESTEP_BITS_ANALOG_PITCH_DELTA)?s->AnalogPitchDelta:0.f,(bits&MOVESTEP_BITS_ANALOG_FORWARD_DELTA)?s->AnalogForwardDelta:0.f,
            (bits&MOVESTEP_BITS_ANALOG_LEFT_DELTA)?s->AnalogLeftDelta:0.f,(bits&MOVESTEP_BITS_BUTTON)?s->Buttons:0ull,
            unsigned((bits&MOVESTEP_BITS_WHEN)!=0)|unsigned((bits&MOVESTEP_BITS_ANALOG_YAW_DELTA)!=0)<<1|unsigned((bits&MOVESTEP_BITS_ANALOG_PITCH_DELTA)!=0)<<2|
            unsigned((bits&MOVESTEP_BITS_ANALOG_FORWARD_DELTA)!=0)<<3|unsigned((bits&MOVESTEP_BITS_ANALOG_LEFT_DELTA)!=0)<<4|
            unsigned((bits&MOVESTEP_BITS_BUTTON)!=0)<<5|unsigned((bits&MOVESTEP_BITS_PRESSED)!=0)<<6,(bits&MOVESTEP_BITS_PRESSED)?s->Pressed:false};
        t.finite&=std::isfinite(d.when)&&std::isfinite(d.yaw)&&std::isfinite(d.pitch)&&std::isfinite(d.forward)&&std::isfinite(d.left);
        t.ordered&=d.when>=last&&d.when>=0&&d.when<=1;last=d.when;
        if(d.when==0)t.opening_sum+=d.yaw;
        t.end_sum+=d.yaw;
    }
    t.finite&=std::isfinite(t.opening_sum)&&std::isfinite(t.end_sum);
    return t;
}
}
