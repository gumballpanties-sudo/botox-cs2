// Mori CMovement.cpp run (autostrafe_type == 1) + reverie_autostrafe_native.h collect + CPrediction reverie_step, on botox:
// the start state off RunCommandTrial::CommandStart (Mori prediction::pre after its Update to command - 1), the native
// prediction of the written cmd off one RunCommandTrial tick (Mori reverie_simulate; its post-prediction service reads),
// restored after. Mori's FinishInputState (movement vtable 30 / 31, force_button) only keeps its own advanced native state
// consistent: botox's trial restores every byte instead and the game predicts the cmd itself.
#include "mori_strafe.h"
#include "../velocity_movement.h"
#include "../solace_common.h"
#include "../mori_shared/native.h"
#include "../mori_shared/command.h"
#include "../../prediction/run_command_trial.h"
#include "../../../config/variables.h"
#include "../../../../valve/functions/entity_system.h"
#include <array>
#include <cstring>
#include <vector>
#include "reverie_autostrafe.h"

namespace mori::movement::advanced_strafe
{
namespace
{
using SolacePort::Field;
// Mori EConVarType
constexpr std::uint32_t type_bool=0,type_float32=7;

Controller advanced_autostrafe;
void *actor{};

struct Pre
{
    Vector velocity,abs_velocity;
    unsigned flags{};
};

struct Planned
{
    bool valid{};
    std::uint32_t command{};
    Output out;
    std::uint64_t buttons[3]{};
};
Planned planned;

template<class T> bool read(const void *owner,const char *type,const char *name,T &out)
{
    const auto offset=Field(type,name);
    return owner && offset && shared::copy(static_cast<const char *>(owner)+offset,&out,sizeof(out));
}

// CCSGOInput current_move_data.viewangles (Mori reads +0x68c = its y). Proven on the installed client (timestamp 6b04b843):
// GetViewAngles (botox sig, 0xb6ba40) with no subtick entries returns `lea rax,[rcx+688h]` at +0x36
std::uint32_t move_data_angles()
{
    static const std::uint32_t offset=[]
    {
        const std::uint8_t *fn=Utils::Memory::SignatureScan("client.dll","4C 8B C1 85 D2 74 ? 48 8D 05");
        std::uint8_t code[8]{};
        std::uint32_t found=0;
        if(fn && shared::copy(fn+0x36,code,sizeof(code)) && code[0]==0x48 && code[1]==0x8d && code[2]==0x81 && code[7]==0xc3)
            std::memcpy(&found,code+3,4);
        if(found!=0x688)
        {
            MESSAGE_INFO("[strafe] advanced: CCSGOInput move data angles not proven (GetViewAngles %p, +0x%X != 0x688), advanced strafe yields",fn,found);
            return 0u;
        }
        return found;
    }();
    return offset;
}

bool read_pre(void *pawn,Pre &pre)
{
    const auto net=Field("C_BaseEntity","m_vecVelocity");
    float abs[3]{};
    if(!net || !read(pawn,"C_BaseEntity","m_fFlags",pre.flags) || !read(pawn,"C_BaseEntity","m_vecAbsVelocity",abs))return false;
    // CNetworkVelocityVector: 16-byte prefix, 8-byte components (Mori redesigned.inc read_new_state)
    float networked[3]{};
    for(unsigned i=0;i<3;++i)
        if(!shared::copy(static_cast<char *>(pawn)+net+0x10+8*i,networked+i,4) || !std::isfinite(networked[i]) || !std::isfinite(abs[i]))return false;
    pre.velocity={networked[0],networked[1],networked[2]};
    pre.abs_velocity={abs[0],abs[1],abs[2]};
    return true;
}

// Mori advanced_strafe::collect (Reverie Ctx::Fill/GetWeaponData + AirStrafer's direct service reads)
bool collect(void *pawn,void *movement,bool jumping,Input &out,const Pre &pre)
{
    void *services{};std::uint32_t handle{};
    if(!read(pawn,"C_BasePlayerPawn","m_pWeaponServices",services) || !services ||
       !read(services,"CPlayer_WeaponServices","m_hActiveWeapon",handle))return false;
    const C_BaseHandle weapon_handle(handle);
    auto *weapon=weapon_handle.IsValid()?EntitySystem::GetEntityByHandle(weapon_handle):nullptr;
    if(!weapon)return false;
    const auto subclass=Field("C_BaseEntity","m_nSubclassID");
    void *data{};
    if(!subclass || !shared::copy(reinterpret_cast<char *>(weapon)+subclass+8,&data,sizeof(data)) || !data)return false;
    float maxspeed{},scale{},forward{},left{},friction{},stamina{};
    std::array<float,2> speeds{};int mode{};unsigned flags{};
    std::uint64_t buttons[4]{}; // CInButtonState: vtable, buttonstate1 / 2 / 3
    if(!read(movement,"CPlayer_MovementServices","m_flMaxspeed",maxspeed) || !read(data,"CCSWeaponBaseVData","m_flMaxSpeed",speeds) ||
       !read(weapon,"C_CSWeaponBase","m_weaponMode",mode) || !read(pawn,"C_BaseEntity","m_flActualGravityScale",scale) ||
       !read(movement,"CPlayer_MovementServices","m_nButtons",buttons) ||
       !read(movement,"CPlayer_MovementServices","m_flCmdForwardMove",forward) ||
       !read(movement,"CPlayer_MovementServices","m_flCmdLeftMove",left) ||
       !read(movement,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",friction) ||
       !read(movement,"CCSPlayer_MovementServices","m_flStamina",stamina) || !read(pawn,"C_BaseEntity","m_fFlags",flags))return false;
    auto *input=Interfaces::pCSGOInput;
    const auto angles=move_data_angles();
    if(!input || !angles || !shared::copy(reinterpret_cast<char *>(input)+angles+4,&out.yaw,sizeof(out.yaw)))return false;
    out.velocity=pre.velocity;
    out.abs_velocity=pre.abs_velocity;
    out.flags=pre.flags;
    out.previous_buttons=buttons[1];
    out.previous_forward=forward;out.previous_left=left;
    out.max_speed=maxspeed;
    out.weapon_max_speed[0]=speeds[0];out.weapon_max_speed[1]=speeds[1];
    out.weapon_mode=mode;out.gravity_scale=scale;
    out.surface_friction=friction;out.stamina=stamina;out.jumping=jumping;
    auto *cvars=Interfaces::pConVar;
    if(!cvars)return false;
    static const char *names[]={"sv_airaccelerate","sv_air_max_wishspeed","sv_maxspeed",
        "sv_gravity","sv_staminarecoveryrate","sv_quantize_movement_input","sv_enablebunnyhopping"};
    static CConVar *vars[7]{};
    for(unsigned i=0;i<7;++i) if(!vars[i]) vars[i]=cvars->GetConVar(names[i]);
    float *floats[]={&out.air_accel,&out.air_max_wishspeed,&out.sv_maxspeed,&out.gravity,&out.stamina_recovery};
    for(unsigned i=0;i<5;++i)
    {
        if(!vars[i] || vars[i]->nType!=type_float32 || !std::isfinite(vars[i]->value.fl))return false;
        *floats[i]=vars[i]->value.fl;
    }
    if(!vars[5] || vars[5]->nType!=type_bool || !vars[6] || vars[6]->nType!=type_bool)return false;
    out.quantize=vars[5]->value.i1;out.enable_bunnyhopping=vars[6]->value.i1;
    for(float value : {out.yaw,maxspeed,speeds[0],speeds[1],scale,forward,left,friction,stamina,
                       out.velocity.x,out.velocity.y,out.velocity.z,out.abs_velocity.x,out.abs_velocity.y,out.abs_velocity.z})
        if(!std::isfinite(value))return false;
    return true;
}

// Mori bhop::prepare (Reverie Ctx::Fill clears the original subticks): the game's move keys, analog and view-only steps go;
// the button steps botox's features wrote before (bhop / jumpbug / long jump ...) stay
void prepare(::CUserCmd *pCommand)
{
    RemoveMovementSteps(pCommand,MOVE_KEYS,true);
    RemoveAngleOnlySteps(pCommand);
}

bool wrote(const Output &out)
{
    return out.count || out.move_set;
}

void apply(::CUserCmd *pCommand,const Output &out,const std::uint64_t buttons[3])
{
    prepare(pCommand);
    for(int i=0;i<out.count;++i)
    {
        const Step &s=out.steps[i];
        CSubtickMoveStep *step=AddStep(pCommand,0,false,s.when,s.forward,s.left,false,true,false);
        if(step && s.has_yaw)
        {
            step->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
            step->AnalogYawDelta=s.yaw;
        }
    }
    if(out.move_set)SetBaseMove(pCommand,out.forward,out.left);
    WriteButtonStates(pCommand,MOVE_KEYS,buttons[0],buttons[1],buttons[2]);
    SortSubtickSteps(pCommand);
}

void yield(const char *why)
{
    static ULONGLONG last=0;
    if(LogEvery(last,2000))MESSAGE_INFO("[strafe] advanced: %s",why);
}
}

void plan(::CUserCmd *pCommand)
{
    planned.valid=false;
    C_CSPlayerPawn *pawn=Globals::LocalPlayerPawn;
    CCSPlayerController *controller=Globals::LocalPlayerController;
    const bool active=GET_VARIABLE(g_variables.m_mv_air_strafe,bool) && VelocityKey(g_variables.m_mv_air_strafe_key);
    if(pawn!=actor || !active || MoveTypeNow()!=MovementInternal::MOVETYPE_WALK)advanced_autostrafe.reset();
    actor=pawn;
    // Mori: strafe_active && !jumpbug_owns_input, on its prepared native baseline
    if(!active || JumpBugActive || !pawn || !controller || MoveTypeNow()!=MovementInternal::MOVETYPE_WALK)return;
    if(!RunCommandTrial::Ready() || RunCommandTrial::Running()){yield("native prediction unavailable");return;}
    void *movement{};
    if(!read(pawn,"C_BasePlayerPawn","m_pMovementServices",movement) || !movement)return;

    const std::uint32_t number=pCommand->CommandNumber;
    // Mori jumping = edgejump owns the jump || bunnyhop pressed before prediction (botox: a jump press of ours in this cmd)
    const bool jumping=JumpPressCommand==number;
    Pre before_state;Input advanced_input;bool ready=false;
    if(!RunCommandTrial::CommandStart(controller,pawn,pCommand,[&]{ready=read_pre(pawn,before_state) && collect(pawn,movement,jumping,advanced_input,before_state);}))
    {yield("no command start");return;}
    if(!ready){yield("collect failed (weapon VData / services / cvars / move data yaw)");return;}
    std::vector<::CUserCmd *> before;
    const bool predicted=RunCommandTrial::Unpredicted(controller,pawn,pCommand,before);

    shared::CommandBackup backup(*pCommand);
    if(backup.count<0){yield("command unreadable");return;}
    prepare(pCommand);
    Output out;
    out.base_steps=SubtickStepCount(pCommand);
    Cmd command;
    command.button_states.buttonstate1=pCommand->ButtonState.Value;
    command.button_states.buttonstate2=pCommand->ButtonState.ValueChanged;
    command.button_states.buttonstate3=pCommand->ButtonState.ValueScroll;
    const CBaseUserCmdPB *base=pCommand->CSGOUserCmd.BaseUserCmd;
    command.cmd.b.out=&out;
    command.cmd.b.angles.yaw_=base->ViewAngles?base->ViewAngles->Angle.y:0.f;

    advanced_autostrafe.run(command,advanced_input);
    const int steps=out.count;

    // Mori reverie_step: the cmd as written through the game's movement, then AirStuck against the services it leaves
    bool after_ran=false;
    if(predicted)
    {
        std::uint64_t buttons[3]={command.button_states.buttonstate1,command.button_states.buttonstate2,command.button_states.buttonstate3};
        apply(pCommand,out,buttons);
        Input after_input;bool after_ready=false;
        const int ticks=RunCommandTrial::Run(controller,pawn,pCommand,before,1,[&](int)->bool
        {
            after_ready=collect(pawn,movement,jumping,after_input,before_state);
            return true;
        });
        if(ticks>0 && after_ready)
        {
            advanced_autostrafe.after(command,after_input);
            after_ran=true;
        }
    }
    if(!backup.restore()){yield("command restore failed");return;}
    if(!predicted)yield("unpredicted commands unreadable, AirStuck skipped");

    planned.valid=wrote(out);
    planned.command=number;
    planned.out=out;
    planned.buttons[0]=command.button_states.buttonstate1;
    planned.buttons[1]=command.button_states.buttonstate2;
    planned.buttons[2]=command.button_states.buttonstate3;

    static ULONGLONG last=0;
    if(planned.valid && LogEvery(last,1000))
        MESSAGE_INFO("[strafe] advanced: cmd %u, %d steps (%d kept), move %.2f/%.2f, quantize %d, %s%s",number,steps,out.base_steps,out.forward,out.left,
            advanced_input.quantize?1:0,after_ran?"after ran":"after skipped",(command.button_states.buttonstate1&IN_SPEED)?", air stuck":"");
}

bool emit(::CUserCmd *pCommand)
{
    if(!planned.valid || planned.command!=pCommand->CommandNumber)return false;
    apply(pCommand,planned.out,planned.buttons);
    MoveRebuiltCommand=pCommand->CommandNumber;
    return true;
}

void reset()
{
    advanced_autostrafe.reset();
    planned.valid=false;
}
}

namespace MoriStrafe
{
void Plan(CUserCmd* pCommand)
{
    mori::movement::advanced_strafe::plan(pCommand);
}

bool Emit(CUserCmd* pCommand)
{
    return mori::movement::advanced_strafe::emit(pCommand);
}

void Reset()
{
    mori::movement::advanced_strafe::reset();
}
}
