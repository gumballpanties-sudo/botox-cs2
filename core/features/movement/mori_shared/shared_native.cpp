#include "native.h"
#include "command.h"
#include "../solace_common.h"
#include "../../prediction/run_command_trial.h"
#include "../../../../valve/functions/entity_system.h"
#include <bitset>
#include <algorithm>
#include <cmath>
#include <cstring>
#undef min
#undef max
namespace mori::movement::shared
{
namespace
{
physics::State_t cached_root{};
std::vector<CUserCmd *> cached_before;
unsigned cached_actor{},cached_sequence{};
bool root_cached{};
struct Variable {const char *name;unsigned offset;CConVar *value{};bool toggle{};};
Variable vars[]={
    {"sv_gravity",0},{"sv_airaccelerate",4},{"sv_air_max_wishspeed",8},
    {"sv_maxvelocity",12},{"sv_maxspeed",16},{"sv_bounce",20},
    {"sv_walkable_normal",24},{"sv_standable_normal",28},{"sv_stepsize",32},
    {"sv_staminarecoveryrate",36},{"sv_timebetweenducks",40},{"sv_friction",44},
    {"sv_stopspeed",48},{"sv_accelerate",52},{"sv_step_move_vel_min",56},
    {"sv_jump_precision_enable",60,nullptr,true},{"sv_legacy_jump",61,nullptr,true},
    {"sv_optimizedmovement",62,nullptr,true},{"sv_quantize_movement_input",63,nullptr,true},
    {"sv_subtick_movement_view_angles",64,nullptr,true},{"sv_accelerate_use_weapon_speed",65,nullptr,true},
    {"sv_enablebunnyhopping",66,nullptr,true},{"sv_jump_impulse",72},
    {"sv_bhop_time_window",76},{"sv_jump_spam_penalty_time",80},
    {"sv_autobunnyhopping",84,nullptr,true}
};
// Mori EConVarType
constexpr std::uint32_t type_bool=0,type_int32=3,type_float32=7;
bool initialized{},bindings_ready{};
ULONGLONG next_startup_retry{};
const char *bindings_reason="Pixelsurf startup unavailable";
const char *missing_field{};
std::uintptr_t encoder_limit_address{},encoder_table_address{};
void cache_var(CConVar *v)
{
    if(!v || !v->szName)return;
    for(auto &entry:vars)if(!std::strcmp(entry.name,v->szName))entry.value=v;
}
bool rules(physics::MoveVars_t &mv)
{
    // Server cvars can be registered after the menu-time OnInit pass. A miss
    // must not permanently disable discovery for the rest of the DLL session.
    if(!initialized || !bindings_ready)initialize();
    if(!initialized || !bindings_ready){missing_field=bindings_reason;return false;}
    for(const auto &entry:vars)
    {
        if(!entry.value){missing_field=entry.name;return false;}
        const auto &v=*entry.value;
        if(entry.toggle)
        {
            if(v.nType!=type_bool && v.nType!=type_int32){missing_field=entry.name;return false;}
            reinterpret_cast<unsigned char *>(&mv)[entry.offset]=v.nType==type_bool?v.value.i1:v.value.i32!=0;
        }
        else
        {
            float value;
            if(v.nType==type_float32)value=v.value.fl;
            else if(v.nType==type_int32)value=float(v.value.i32);
            else {missing_field=entry.name;return false;}
            if(!std::isfinite(value)){missing_field=entry.name;return false;}
            std::memcpy(reinterpret_cast<char *>(&mv)+entry.offset,&value,4);
        }
    }
    mv.jgravity=mv.gravity;mv.jlegacy=mv.legacyjump;
    mv.standable2=mv.standable;mv.stepsize2=mv.stepsize;mv.timebetweenducks2=mv.timebetweenducks;
    if(!mv.subtickangles){missing_field="Subtick view angles disabled by server";return false;}
    const bool valid=mv.gravity>=0 && mv.gravity<=10000 && mv.airaccelerate>=0 &&
        mv.airaccelerate<=10000 && mv.airmaxwish>0 && mv.airmaxwish<10000 && mv.maxvelocity>0;
    if(!valid)missing_field="Unsupported movement cvar values";
    return valid;
}
struct Host
{
    CUserCmd *cmd{};
    CCSPlayerController *controller{};
    C_CSPlayerPawn *pawn{};
    void *movement{};
};
struct Environment {physics::State_t root{};physics::MoveVars_t rules{};physics::CmdIn_t original{};unsigned actor{},sequence{};};
template<class T> bool read(void *owner,const char *type,const char *name,T &out)
{
    const auto offset=SolacePort::Field(type,name);
    const bool ok=owner && offset && copy(static_cast<char *>(owner)+offset,&out,sizeof(out));
    if(!ok)missing_field=name;
    return ok;
}
bool velocity_coders(void *pawn,physics::MoveVars_t &mv)
{
    unsigned limit{};const void **table{};
    if(!encoder_limit_address || !encoder_table_address ||
       !copy(reinterpret_cast<void *>(encoder_limit_address),&limit,4) || !limit || limit>65536 ||
       !copy(reinterpret_cast<void *>(encoder_table_address),&table,8) || !table)
    {missing_field="Velocity encoder registry not ready";return false;}
    const auto offset=SolacePort::Field("C_BaseEntity","m_vecVelocity");
    if(!offset)return false;
    // CNetworkVelocityVector's inner schema is registered by server.dll. The
    // current client uses that same verified 40-byte encoded field layout.
    if(offset!=0x430){missing_field="Unsupported network velocity layout";return false;}
    for(int i=0;i<3;++i)
    {
        const auto axis=16+i*8;
        std::uint16_t reg{};const std::byte *encoder{};std::array<std::byte,32> data{};
        if(!copy(static_cast<char *>(pawn)+offset+axis+4,&reg,2) || reg>=limit ||
           !copy(table+reg,&encoder,8) || !encoder || !copy(encoder,data.data(),data.size()))
        {missing_field="Network velocity encoder unavailable";return false;}
        auto &q=mv.velCoder[i];std::memcpy(&q,data.data(),24);
        q.bits=std::to_integer<unsigned char>(data[29]);q.flags=std::to_integer<unsigned char>(data[30]);
        q.valid=std::isfinite(q.low) && std::isfinite(q.high) && q.low<q.high &&
            std::isfinite(q.scale) && std::isfinite(q.inv) && q.scale>0 && q.inv>0;
        if(!q.valid){missing_field="Invalid network velocity quantizer";return false;}
    }
    mv.coderValid=1;return true;
}
// Mori prediction::capture_start + its prestate: the movement's starting values, read at the start of the command's tick.
bool start_state(Host &h,physics::State_t &s)
{
    const auto pawn=static_cast<void *>(h.pawn);float origin[3];
    if(!RunCommandTrial::PredictedOrigin(h.pawn,origin)){missing_field="Predicted origin unavailable";return false;}
    std::memcpy(&s.origin,origin,12);
    std::uint32_t ground{};float stamina{},duck{},friction{};int tick{};
    if(!read(pawn,"C_BaseEntity","m_vecAbsVelocity",s.velocity) || !read(pawn,"C_BaseEntity","m_fFlags",s.flags) ||
       !read(pawn,"C_BaseEntity","m_hGroundEntity",ground) || !read(h.movement,"CCSPlayer_MovementServices","m_flStamina",stamina) ||
       !read(h.movement,"CCSPlayer_MovementServices","m_flDuckAmount",duck) ||
       !read(h.movement,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",friction) ||
       !read(h.controller,"CBasePlayerController","m_nTickBase",tick))return false;
    for(float value:{s.origin.x,s.origin.y,s.origin.z,s.velocity.x,s.velocity.y,s.velocity.z})if(!std::isfinite(value)){missing_field="Non-finite start origin / velocity";return false;}
    s.ground=(s.flags&1)?ground:0;s.surfaceFriction=friction;
    s.duckAmount=duck;s.stamina=stamina;
    s.tick=s.tickbase=s.tick2=tick;s.valid=1;
    // CInButtonState: vtable, then buttonstate1 / 2 / 3
    std::uint64_t previous[4]{};
    if(!read(h.movement,"CPlayer_MovementServices","m_nButtons",previous))return false;
    s.buttons[0]=previous[1];s.buttons[1]=previous[2];s.buttons[2]=previous[3];
    if(!read(h.movement,"CPlayer_MovementServices","m_flCmdForwardMove",s.cmdMove.x) ||
       !read(h.movement,"CPlayer_MovementServices","m_flCmdLeftMove",s.cmdMove.y) ||
       !read(h.movement,"CPlayer_MovementServices","m_flCmdUpMove",s.cmdMove.z) ||
       !read(h.movement,"CPlayer_MovementServices","m_vecLastMovementImpulses",s.lastImpulses))return false;
    auto mv=[&](const char *name,auto &value){return read(h.movement,"CCSPlayer_MovementServices",name,value);};
    if(!mv("m_bDucked",s.ducked) || !mv("m_bDucking",s.ducking) || !mv("m_flDuckSpeed",s.duckSpeed) ||
       !mv("m_flLastDuckTime",s.lastDuckTime) || !mv("m_bDuckOverride",s.duckOverride) ||
       !mv("m_duckUntilOnGround",s.duckUntilGround) || !mv("m_bJumpApexPending",s.jumpApex) ||
       !mv("m_flAccumulatedJumpError",s.jumpError) || !mv("m_vecWalkWishVel",s.walkWishVel) ||
       !mv("m_vecLastPositionAtFullCrouchSpeed",s.lastFullCrouchPos) ||
       !mv("m_bUseFrictionStashedSpeed",s.useStashed) || !mv("m_flUseFrictionStashedSpeedUntilFrac",s.stashedUntilFrac) ||
       !mv("m_flFrictionStashedSpeed",s.stashedSpeed) || !mv("m_fStashGrenadeParameterWhen",s.f268))return false;
    if(!read(h.movement,"CPlayer_MovementServices_Humanoid","m_flFallVelocity",s.fallVelocity) ||
       !read(h.movement,"CPlayer_MovementServices","m_flMaxspeed",s.maxspeed) ||
       !read(pawn,"C_BaseEntity","m_vecBaseVelocity",s.basevel) ||
       !read(pawn,"C_BaseEntity","m_flActualGravityScale",s.gravityScale) ||
       !read(pawn,"C_CSPlayerPawn","m_flVelocityModifier",s.velocityModifier))return false;
    auto modern=SolacePort::Field("CCSPlayer_MovementServices","m_ModernJump");
    if(!modern){missing_field="m_ModernJump";return false;}auto *jump=static_cast<char *>(h.movement)+modern;
    physics::Vec_t landed;
    if(!read(jump,"CCSPlayerModernJump","m_nLastLandedTick",s.lastLanded) ||
       !read(jump,"CCSPlayerModernJump","m_flLastLandedVelocityX",landed) ||
       !read(jump,"CCSPlayerModernJump","m_nLastActualJumpPressTick",s.lastActualJumpPress) ||
       !read(jump,"CCSPlayerModernJump","m_nLastUsableJumpPressTick",s.lastUsableJumpPress) ||
       !mv("m_nLastJumpTick",s.lastJump) || !mv("m_flLastJumpVelocityZ",s.lastJumpVelZ))return false;
    s.landedVelX=landed.x;s.landedVelY=landed.y;s.landedVelZ=landed.z;
    if(!read(h.movement,"CPlayer_MovementServices","m_arrForceSubtickMoveWhen",s.forceWhen))return false;
    s.f240=(s.flags&0x40)!=0;s.f241=(s.flags&1)==0;s.f242=1;s.f243=s.jumpApex;
    s.f244=s.velocity.z;s.f248=s.basevel.z;s.f252=s.gravityScale;
    s.f256=s.lastLanded;s.f264=s.landedVelZ;s.f272=s.useStashed;s.f276=s.stashedUntilFrac;
    float water{};
    if(!read(pawn,"C_BaseEntity","m_flWaterLevel",water))return false;
    if(water>=.5f || s.f240){missing_field="In water / flag 0x40";return false;}
    return true;
}
bool capture(Host &h,Environment &env,std::vector<CUserCmd *> &before)
{
    missing_field=nullptr;
    if(!RunCommandTrial::Ready()){missing_field="RunCommandTrial not ready";return false;}
    if(!rules(env.rules) || !velocity_coders(h.pawn,env.rules))return false;
    auto &s=env.root;
    if(root_cached && cached_actor==env.actor && cached_sequence==env.sequence){s=cached_root;before=cached_before;}
    else
    {
    if(!RunCommandTrial::Unpredicted(h.controller,h.pawn,h.cmd,before)){missing_field="Unpredicted commands unavailable";return false;}
    bool ok=false;
    if(!RunCommandTrial::CommandStart(h.controller,h.pawn,h.cmd,[&]{ok=start_state(h,s);})){missing_field="CommandStart failed";return false;}
    if(!ok){if(!missing_field)missing_field="Start state unreadable";return false;}
    cached_root=s;cached_before=before;cached_actor=env.actor;cached_sequence=env.sequence;root_cached=true;
    }
    const auto collision=SolacePort::Field("C_BaseModelEntity","m_Collision");
    physics::Vec_t mins,maxs;
    if(!collision || !read(reinterpret_cast<char *>(h.pawn)+collision,"CCollisionProperty","m_vecMins",mins) ||
       !read(reinterpret_cast<char *>(h.pawn)+collision,"CCollisionProperty","m_vecMaxs",maxs))return false;
    if(std::abs(mins.x+16)>.01f || std::abs(mins.y+16)>.01f || std::abs(mins.z)>.01f ||
       std::abs(maxs.x-16)>.01f || std::abs(maxs.y-16)>.01f || maxs.z<53 || maxs.z>73){missing_field="m_Collision is not the player hull";return false;}
    env.rules.hullStand={{-16,-16,0},{16,16,72}};env.rules.hullDuck={{-16,-16,0},{16,16,54}};
    // the active weapon's VData (entity + m_nSubclassID + 8, botox oldhuds) m_flMaxSpeed[m_weaponMode == 1]
    void *services{};std::uint32_t handle{};void *data{};std::array<float,2> speeds{};int mode{};
    if(!read(h.pawn,"C_BasePlayerPawn","m_pWeaponServices",services) || !services ||
       !read(services,"CPlayer_WeaponServices","m_hActiveWeapon",handle))return false;
    auto *weapon=EntitySystem::GetEntityByHandle(C_BaseHandle(handle));
    const auto subclass=SolacePort::Field("C_BaseEntity","m_nSubclassID");
    if(!weapon || !subclass || !copy(reinterpret_cast<char *>(weapon)+subclass+8,&data,8) || !data){missing_field="Active weapon data unavailable";return false;}
    if(
       !read(data,"CCSWeaponBaseVData","m_flMaxSpeed",speeds) || !read(weapon,"C_CSWeaponBase","m_weaponMode",mode))return false;
    env.rules.weaponMaxspeed=speeds[mode==1?1:0];
    env.rules.curtime=float(s.tick)/64.f;
    float ent=1;if(!read(h.pawn,"C_BaseEntity","m_flFriction",ent))return false;env.rules.entFriction=ent;
    const auto *b=h.cmd->CSGOUserCmd.BaseUserCmd;auto &in=env.original;
    in.yaw=b->ViewAngles?b->ViewAngles->Angle.y:0.f;in.pitch=b->ViewAngles?b->ViewAngles->Angle.x:0.f;
    in.f0=std::bit_cast<int>(b->ForwardMove);in.f4=std::bit_cast<int>(b->SideMove);in.f16=std::bit_cast<int>(b->UpMove);
    in.buttons[0]=h.cmd->ButtonState.Value;in.buttons[1]=h.cmd->ButtonState.ValueChanged;in.buttons[2]=h.cmd->ButtonState.ValueScroll;
    const int size=b->SubtickMoves.nCurrentSize;
    if(size<0 || size>64){missing_field="Subtick move count out of range";return false;}
    for(int i=0;i<size;++i)
    {
        const auto *v=step_at(const_cast<CBaseUserCmdPB *>(b),i);if(!v)return false;
        // Pixelsurf replaces analog/owned-direction events; retaining those in
        // its input tape needlessly rejected a command rebuilt after AS's
        // 32-sample writer. Keep only independent button events for simulation.
        const bool has_pitch=(v->HasBits&MOVESTEP_BITS_ANALOG_PITCH_DELTA)!=0;
        const auto button=(v->HasBits&MOVESTEP_BITS_BUTTON)?v->Buttons&~0x61cull:0;
        if(!button && !has_pitch)continue;
        if(in.count>=24){missing_field="Too many independent input events";return false;}
        auto &e=in.e[in.count];in.order[in.count]=in.count;
        e.button=button;e.pressed=v->Pressed;e.when=v->When;
        if(has_pitch){e.hasPitch=1;e.dpitch=v->AnalogPitchDelta;}
        ++in.count;
    }
    for(float v:{s.origin.x,s.origin.y,s.origin.z,s.velocity.x,s.velocity.y,s.velocity.z,s.gravityScale,
        s.duckAmount,s.surfaceFriction,s.maxspeed,s.velocityModifier,in.yaw,in.pitch})if(!std::isfinite(v))return false;
    return s.gravityScale>=0 && s.duckAmount>=0 && s.duckAmount<=1 && s.maxspeed>0 && env.rules.weaponMaxspeed>0;
}
// Mori IEngineCVar::FindVarByIndex (tier0, the same pattern botox's IEngineCvar uses)
CConVar *find_var_by_index(void *cvars,std::uint64_t index)
{
    using Fn=CConVar *(__fastcall *)(void *,std::uint64_t);
    static const auto fn=reinterpret_cast<Fn>(Utils::Memory::SignatureScan("tier0.dll","48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B DA 48 8D B9 ? ? ? ? 48 8B F1 FF 15 ? ? ? ? 8B D0 39 47 ? 75 ? 66 FF 47 ? EB ? 8B 07 90 85 C0 75 ? B9 ? ? ? ? F0 0F B1 0F 75 ? 66 C7 47 ? ? ? 89 57 ? EB ? 48 8B CF E8 ? ? ? ? BA"));
    return fn?fn(cvars,index):nullptr;
}
}
bool copy(const void *from,void *to,std::size_t size)
{
    __try{std::memcpy(to,from,size);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
const TraceApi &trace_api()
{
    static TraceApi api;static bool resolved{};
    if(resolved)return api;
    resolved=true;
    // botox solace_common.cpp signatures (TracePlayerBBox, the movement filter call, lea rcx,[rbx+0x7b0]) and Mori's
    // GetTraceMask (0x8e11e0) prologue widened to a unique pattern; all four checked against client.dll build 14201
    api.hull=reinterpret_cast<TraceApi::Hull>(Utils::Memory::SignatureScan("client.dll",
        "48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00 4C 8B B5 F0 00 00 00"));
    if(auto *call=Utils::Memory::SignatureScan("client.dll","00 00 41 B8 00 01 00 00 E8 ? ? ? ? 4C 39 7F 38"))
        api.filter=reinterpret_cast<TraceApi::Filter>(Utils::Memory::RelativeAddress(call+8,1,5));
    api.mask=reinterpret_cast<TraceApi::Mask>(Utils::Memory::SignatureScan("client.dll",
        "40 53 48 83 EC 20 48 83 79 38 00 48 8B D9 75 05 E8 ? ? ? ? 48 8B 4B 38 48 85 C9 74 ? 8B 81 ? ? ? ? C1 E8 04 A8 01"));
    if(auto *lea=Utils::Memory::SignatureScan("client.dll","48 8D 8B ? ? ? ? 48 89 44 24 28 48 8D 45 80 F3 0F 11 44 24 68 F3 0F 58 05"))
        api.context=*reinterpret_cast<std::uint32_t *>(lea+3);
    if(!api.ready())
        MESSAGE_ERROR("[mori ps] movement trace missing (hull %p, filter %p, mask %p, context +0x%X): pixelsurf off",
            reinterpret_cast<void *>(api.hull),reinterpret_cast<void *>(api.filter),reinterpret_cast<void *>(api.mask),api.context);
    return api;
}
void initialize()
{
    if(initialized && bindings_ready)return;
    const auto now=GetTickCount64();
    if(initialized && now<next_startup_retry)return;
    next_startup_retry=now+1000;
    auto *cvars=Interfaces::pConVar;if(!cvars)return;
    for(auto &v:vars)if(!v.value)v.value=cvars->GetConVar(v.name);
    // The public iterator omits developer cvars. Read their registry indices
    // without unlocking flags or changing values; index lookup retains its lock.
    std::byte *nodes{};std::uint16_t index{};
    if(copy(reinterpret_cast<char *>(cvars)+0x50,&nodes,8) && nodes &&
       copy(reinterpret_cast<char *>(cvars)+0x58,&index,2))
    {
        static std::bitset<65536> visited;visited.reset();
        while(index!=0xffff && !visited[index])
        {
            visited.set(index);cache_var(find_var_by_index(cvars,index));
            if(!copy(nodes+std::size_t(index)*16+0xa,&index,2))break;
        }
    }
    bindings_ready=trace_api().ready();
    bindings_reason="Installed game does not match Pixelsurf tracing";
    const auto tier=GetModuleHandleW(L"tier0.dll");
    const auto encoder=reinterpret_cast<std::uintptr_t>(tier?GetProcAddress(tier,"GetQuantizedFloatEncoderByReg"):nullptr);
    std::array<unsigned char,24> code{};
    constexpr unsigned char prefix[]{0x48,0x83,0xec,0x48,0x0f,0xb7,0x01,0x3b,0x05};
    if(encoder && copy(reinterpret_cast<void *>(encoder),code.data(),code.size()) && !std::memcmp(code.data(),prefix,sizeof(prefix)))
    {
        std::int32_t count{},table{};std::memcpy(&count,code.data()+9,4);std::memcpy(&table,code.data()+20,4);
        encoder_limit_address=encoder+13+count;encoder_table_address=encoder+24+table;
    }
    else {bindings_ready=false;bindings_reason="Velocity encoder registry unavailable";}
    for(const auto &v:vars)if(!v.value){bindings_ready=false;bindings_reason=v.name;MESSAGE_INFO("[mori ps] required cvar unavailable: %s",v.name);}
    initialized=true;
    MESSAGE_INFO("[mori ps] private physics / native tracing %s",bindings_ready?"ready":"unavailable");
}
bool velocity_encoding(void *pawn,std::array<physics::Coder_t,3> &out)
{
    // botox: no Mori OnInit; mori ps (old caller of initialize) is out of chain
    if(!initialized||!bindings_ready)initialize();
    if(!initialized||!bindings_ready||!pawn)return false;
    const auto *previous=missing_field;
    physics::MoveVars_t values{};const bool ok=velocity_coders(pawn,values);
    missing_field=previous;
    if(!ok)return false;
    std::copy_n(values.velCoder,3,out.begin());return true;
}
bool capture_reference(CUserCmd *cmd,CCSPlayerController *controller,C_CSPlayerPawn *pawn,void *movement,unsigned actor,unsigned sequence,
                       physics::State_t &state,physics::MoveVars_t &values,std::vector<CUserCmd *> &before,const char *&reason)
{
    initialize();Environment env;env.actor=actor;env.sequence=sequence;
    Host h;h.cmd=cmd;h.controller=controller;h.pawn=pawn;h.movement=movement;
    if(!cmd||!cmd->CSGOUserCmd.BaseUserCmd||!controller||!pawn||!movement||!trace_api().ready()){reason="Checked native movement context unavailable";return false;}
    if(!capture(h,env,before)){reason=missing_field?missing_field:"Prediction starting state unavailable";return false;}
    state=env.root;values=env.rules;reason=nullptr;return true;
}
void reset(){root_cached=false;cached_before.clear();}
}
