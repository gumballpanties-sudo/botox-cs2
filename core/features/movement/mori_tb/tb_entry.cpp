// Mori texturebug/adapter.cpp (run + host reads) as botox's TextureBug / WriteTextureBug / DrawTextureBug. Lumia only, silent forced.
#include "../solace_plan.h"
#include "CTextureBug.hpp"
#include "adapter.h"
#include "knobs.h"
#include "air_stuck.h"
#include "edge_surf.h"
#include <cstring>
#include <string>
#include <tuple>

namespace n_indicators
{
	void chat_print( const std::string& html, const std::string& plain );
}

namespace mori::movement::texturebug
{
namespace
{
struct Options
{
    bool enabled=true,silent=true,hit_notification=false,advanced=true,long_hold=true,needs_keys=false,stationary=false,auto_crouch=true,diagnostics=false;
    int hold_ticks=0,hold_variants=1;
    float range=128,search_ms=7.9f;
};
int last_type=-1;unsigned actor{},last_sequence{};bool have_sequence{};
std::array<std::uint32_t,8> last_settings{};
std::array<std::uint32_t,43> last_start{};unsigned start_sequence{};bool have_start{};
DecisionWork command_work;
DecisionWork* borrowed_work{}; // Mori thread_local: the edgesurf solver's work while it runs (game thread only, no thread_local)
// botox: the host context of the published command, for WriteTextureBug's rewrite (Mori replay_edgesurf's context)
source_move::Host published;bool have_published{};unsigned published_command{};
bool last_owns{},last_hit{};

// always-on ride line (the TB-HYBRID line needs diagnostics): speed in, out and lowest, to judge "tb loses speed"
struct RideSpeed {bool riding{};int cmds{},feet{},head{};double first{},lowest{},last{};} ride_speed;
// botox 12-05: why it ended (rides split 40/41/41 cmds with one cmd between, no reason in the log)
void track_ride(bool owns,bool valid,const std::array<float,3>& velocity,const char* reason)
{
    auto& r=ride_speed;
    const double speed=valid?std::hypot(double(velocity[0]),double(velocity[1])):r.last;
    if(owns&&!r.riding){r={};r.riding=true;r.first=r.lowest=speed;}
    if(owns){++r.cmds;r.feet+=command_work.lower_acquired;r.head+=command_work.upper_acquired;r.lowest=(std::min)(r.lowest,speed);r.last=speed;return;}
    if(r.riding&&r.cmds>=2){
        const auto& d=command_work;
        MESSAGE_INFO("[texturebug] ride over: %d cmds (wall at feet %d, head %d), %.1f -> %.1f u/s (lowest %.1f): %s | phase %s, rejected %s, rejects %u/%u/%u/%u/%u/%u/%u/%u, held %d, hold lost %d, gap %.5f",
            r.cmds,r.feet,r.head,r.first,r.last,r.lowest,reason?reason:"?",d.phase?d.phase:"?",d.rejected?d.rejected:"?",
            d.rejects[0],d.rejects[1],d.rejects[2],d.rejects[3],d.rejects[4],d.rejects[5],d.rejects[6],d.rejects[7],d.selected.held_ticks,int(d.hold_lost),d.gap);
    }
    r.riding=false;
}

// botox 12-05 eve: why a held bind did not take an airborne cmd (the ride line only starts once caught), once a second
struct MissLog {ULONGLONG last{};int total{},count{};std::array<const char*,6> reason{};std::array<int,6> times{};} miss;
void track_miss(bool owns,bool entered,const char* reason)
{
    auto& m=miss;
    if(owns||!entered||!reason||(host().root.flags&FL_ONGROUND))return;
    ++m.total;
    int at=0;
    while(at<m.count&&std::strcmp(m.reason[at],reason)!=0)++at;
    if(at<m.count)++m.times[at];
    else if(m.count<int(m.reason.size())){m.reason[m.count]=reason;m.times[m.count++]=1;}
    if(!SolacePort::Every(m.last,1000))return;
    std::string text;
    for(int i=0;i<m.count;++i)text+=(i?"; ":"")+std::string(m.reason[i])+" x"+std::to_string(m.times[i]);
    MESSAGE_INFO("[texturebug] not caught (%d airborne cmds): %s",m.total,text.c_str());
    const ULONGLONG last=m.last;m={};m.last=last;
}

auto start_identity() -> std::array<std::uint32_t,43>
{
    const auto &h=host();std::array<std::uint32_t,43> key{};unsigned at=0;
    for(float v:h.root.origin)key[at++]=float_key(v);
    for(float v:h.root.velocity)key[at++]=float_key(v);
    for(float v:h.root.networked_origin)key[at++]=float_key(v);
    for(float v:h.root.networked_velocity)key[at++]=float_key(v);
    for(float v:h.root.last_movement_impulses)key[at++]=float_key(v);
    for(float v:{h.mins.m_x,h.mins.m_y,h.mins.m_z,h.maxs.m_x,h.maxs.m_y,h.maxs.m_z,
        h.gravity,h.gravity_scale,h.maxspeed,h.friction,h.airaccelerate,h.airmaxwish,h.root.duck,h.root.stamina,h.root.surface_friction})key[at++]=float_key(v);
    key[at++]=h.root.flags;key[at++]=h.root.ground;key[at++]=unsigned(h.root.tick);key[at++]=h.root.move_type;key[at++]=h.root.actual_move_type;
    key[at++]=h.move_type;key[at]=h.subtick;
    if(Settings::Misc::LumiaAirStuck||borrowed_work) {
        const auto response=ReadAirResponse(h.root);
        key[40]=response.valid;key[41]=float_key(response.server_maxspeed);key[42]=float_key(response.weapon_maxspeed);
    }
    return key;
}

void reset()
{
    solace_port::reset_head_stuck();GetTextureBug()->Reset();actor=0;last_type=-1;have_sequence=have_start=false;command_work={};have_published=false;last_owns=last_hit=false;
}

bool run(CUserCmd *cmd,void *pawn,void *movement,void *controller,unsigned id,unsigned sequence,bool active,const Options &o,bool &hit)
{
    constexpr int type=lumia;
    const bool silent=o.stationary?o.silent:true;
    hit=false;
    if(!active){track_ride(false,false,{},"switched off");reset();return false;}
    const std::array<std::uint32_t,8> settings={unsigned(type),unsigned(silent),unsigned(o.advanced)|unsigned(o.long_hold)<<1|unsigned(o.needs_keys)<<2|unsigned(o.auto_crouch)<<3,
        unsigned(o.hold_ticks),unsigned(o.hold_variants),float_key(o.range),float_key(o.search_ms),unsigned(o.enabled)|unsigned(o.stationary)<<1};
    const bool changed_context=actor!=id||last_type!=type||settings!=last_settings||
       (have_sequence&&sequence!=last_sequence&&sequence!=last_sequence+1);
    if(changed_context){solace_port::reset_head_stuck();GetTextureBug()->Reset();have_start=false;}
    actor=id;last_type=type;last_settings=settings;last_sequence=sequence;have_sequence=true;
    command_work={};have_published=false;
    Settings::Misc::TextureBugType=type;Settings::Misc::TextureBugSilent=silent;Settings::Misc::TextureBugChatLog=o.hit_notification;
    Settings::Misc::LxTextureBugAdvanced=o.advanced;Settings::Misc::LxTextureBugNeedsKeys=o.needs_keys;Settings::Misc::LxTextureBugLongHold=o.long_hold;
    Settings::Misc::LxTextureBugGrabRange=o.range;Settings::Misc::LxTextureBugSearchMs=o.search_ms;Settings::Misc::LxTextureBugHoldTicks=o.hold_ticks;
    Settings::Misc::LxTextureBugHoldVariants=o.hold_variants;Settings::Debug::TextureBugLog=o.diagnostics;
    Settings::Misc::LumiaTextureBugSearchMs=o.search_ms;
    Settings::Misc::LumiaAirStuck=o.stationary;
    Settings::Misc::LumiaAutoCrouch=o.auto_crouch&&!o.stationary;
    source_move::Diagnostics work;work.reason="Texturebug requires New native prediction";
    bool entered=false,preparation_failed=false,owns=false;
    command_work.phase="Velocity encoders";
    command_work.encoded=shared::velocity_encoding(pawn,command_work.coders);
    if(!command_work.encoded){work.reason="Texturebug velocity encoders unavailable";GetTextureBug()->Reset();}
    else owns=source_move::reference(cmd,pawn,movement,controller,id,sequence,silent,[&]{
        entered=true;
        command_work.phase="Native root ready";
        const auto start=start_identity();
        if(have_start&&start_sequence==sequence&&start!=last_start)GetTextureBug()->Reset();
        have_start=true;start_sequence=sequence;last_start=start;
        std::copy_n(host().root.origin,3,command_work.origin.begin());std::copy_n(host().root.velocity,3,command_work.velocity.begin());command_work.root_valid=true;
        command_work.stationary.enabled=o.stationary;
        command_work.stationary.speed=std::hypot(double(host().root.velocity[0]),double(host().root.velocity[1]));
        const auto started=std::chrono::steady_clock::now();
        const auto incoming=source_move::CaptureMove(cmd);
        auto try_head=[&] {
            const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
            const double allowance=(std::min)(8.,(std::max)(0.,double(o.search_ms)-elapsed));
            const unsigned trials=unsigned((std::max)(0,(std::min)(32,LUMIA_TRIAL_CAP-command_work.evaluated)));
            const unsigned steps=unsigned((std::max)(0,(std::min)(128,LUMIA_STEP_CAP-host().sample.steps)));
            const unsigned traces=unsigned((std::max)(0,(std::min)(256,SolaceMove::TracesLeft())));
            auto head=solace_port::acquire_head_stuck(cmd,pawn,movement,controller,id,sequence,allowance,trials,steps,traces);
            command_work.head_wallbug=head;command_work.evaluated+=int(head.trials);host().sample.steps+=int(head.steps);
            if(head.traces&&!SolaceMove::TakeTrace(int(head.traces)))head.fault=true;
            if(head.fault){host().fault=host().operation_failed=preparation_failed=true;host().sample.reason=head.reason;return false;}
            if(!head.owns)return false;
            GetTextureBug()->Reset();
            command_work.stationary.enabled=true;command_work.stationary.confirmed=head.confirmed;
            command_work.stationary.predicted_stopped=head.forecast_stopped;
            command_work.stationary.forecast_speed=head.terminal_speed;command_work.stationary.first_speed=head.first_speed;
            command_work.stationary.ticks=int(head.held);
            command_work.expected_valid=head.verified;command_work.expected_origin=head.first_origin;command_work.expected_velocity=head.first_velocity;
            command_work.phase="HeadSurf Wallbug publication";command_work.vertical_count=0;command_work.rise.selected=false;
            command_work.path_ticks=int(head.path_count);command_work.selected={};command_work.current_catch=false;
            auto& yaw=command_work.yaw_intent;yaw.context=yaw.selected=true;yaw.silent=true;yaw.original=false;
            yaw.camera=host().camera_yaw;yaw.reference=host().camera_yaw;yaw.target=head.selected.yaw;yaw.key=head.selected.left;
            yaw.normal={head.normal[0],head.normal[1]};yaw.wall=std::hypot(head.normal[0],head.normal[1])>.001f;
            command_work.normal=yaw.normal;
            yaw.when=head.selected.cut;yaw.phase_yaw=head.selected.yaw+head.selected.turn;
            return true;
        };
        // botox: the TB host context of the published command, for WriteTextureBug's rewrite (head stuck rewrites itself)
        auto publish=[&](bool tb_owns){if(tb_owns){published=host();have_published=true;published_command=sequence;}return tb_owns;};
        const bool retained_head=o.stationary&&solace_port::head_stuck_retained();
        if(retained_head) {
            if(try_head())return true;
            if(preparation_failed)return false;
            source_move::RestoreMove(cmd,incoming);
            const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
            Settings::Misc::LumiaTextureBugSearchMs=float((std::max)(.5,double(o.search_ms)-elapsed));
        }
        try{GetTextureBug()->OnCreateMove(cmd);}catch(...){preparation_failed=true;throw;}
        preparation_failed=host().operation_failed||host().fault;
        const bool tb_owns=GetTextureBug()->IsActiveThisTick();
        if(!o.stationary||retained_head||preparation_failed||command_work.stationary.confirmed||command_work.stationary.predicted_stopped)return publish(tb_owns);
        const auto fallback=source_move::CaptureMove(cmd);source_move::RestoreMove(cmd,incoming);
        if(try_head())return true;
        if(preparation_failed)return false;
        source_move::RestoreMove(cmd,fallback);return publish(tb_owns);
    },work);
    hit=owns&&(o.stationary?command_work.stationary.confirmed:GetTextureBug()->IsHitThisTick());
    if(work.fault||preparation_failed||!entered){GetTextureBug()->Reset();have_start=false;}
    if(!owns)have_published=false;
    track_ride(owns,command_work.root_valid,command_work.velocity,work.reason);
    track_miss(owns,entered,work.reason);
    if(!entered)
    {
        static ULONGLONG last=0;
        if(SolacePort::Every(last,5000))MESSAGE_INFO("[texturebug] yields: %s",work.reason?work.reason:"unknown");
    }
    if(o.diagnostics&&((sequence&7)==0||owns!=last_owns||hit!=last_hit))
    {
        const auto& d=command_work;
        DEV_LOG("[texturebug TB-HYBRID-9] cmd %u owns %d hit %d phase %s reason %s | root %.6f %.6f %.6f vel %.5f %.5f %.5f | contact %d hold %d retained %d gap %.7f target %.7f when %.5f yaw %.5f | eval %d cache %d compare %d continue %d quality %d held %d limit %d | rejects %u/%u/%u/%u/%u/%u/%u/%u (%s) | steps %d traces %d ms %.3f\n",
            sequence,owns,hit,d.phase,work.reason,
            d.origin[0],d.origin[1],d.origin[2],d.velocity[0],d.velocity[1],d.velocity[2],
            d.contact,d.holding,d.retained_hold,d.gap,d.hold_gap,d.when,d.yaw,
            d.evaluated,d.cached,d.compared,d.continuations,d.selected.quality,d.selected.held_ticks,d.truncated,
            d.rejects[0],d.rejects[1],d.rejects[2],d.rejects[3],d.rejects[4],d.rejects[5],d.rejects[6],d.rejects[7],d.rejected,
            work.steps,work.traces,work.milliseconds);
    }
    last_owns=owns;last_hit=hit;
    return owns;
}
}

DecisionWork &decision(){return borrowed_work?*borrowed_work:command_work;}

// Mori texturebug/adapter.cpp EdgeSolver: a second controller on the advanced head surf's command (botox host: no NativeSave,
// the head surf side restores the cmd around it; replay = our replay() pattern)
namespace {
struct EdgeSolver {
 CTextureBug controller;DecisionWork work;source_move::Host context;
 double allowance{};
 unsigned actor{},sequence{},root_sequence{},command_number{};bool have_context{},have_root{},published{};
 std::array<std::uint32_t,43> root{};std::array<std::uint32_t,7> options{};
 void copy_from(const EdgeSolver& other){controller.CopySolverState(other.controller);
  std::tie(work,context,allowance,actor,sequence,root_sequence,command_number,have_context,have_root,published,root,options)=
  std::tie(other.work,other.context,other.allowance,other.actor,other.sequence,other.root_sequence,other.command_number,other.have_context,other.have_root,other.published,other.root,other.options);
 }
} edge_solver,edge_before;
bool edge_staged{};
struct EdgeSettings {
 decltype(std::tuple{Settings::Misc::TextureBugType,Settings::Misc::TextureBugSilent,Settings::Misc::TextureBugChatLog,
  Settings::Misc::LxTextureBugAdvanced,Settings::Misc::LxTextureBugNeedsKeys,
  Settings::Misc::LxTextureBugLongHold,Settings::Misc::LxTextureBugGrabRange,Settings::Misc::LxTextureBugSearchMs,
  Settings::Misc::LxTextureBugHoldTicks,Settings::Misc::LxTextureBugHoldVariants,Settings::Misc::LumiaTextureBugSearchMs,
  Settings::Misc::LumiaAirStuck,Settings::Debug::TextureBugLog}) saved;
 EdgeSettings(const Options& o,double allowance):saved{Settings::Misc::TextureBugType,Settings::Misc::TextureBugSilent,Settings::Misc::TextureBugChatLog,
  Settings::Misc::LxTextureBugAdvanced,Settings::Misc::LxTextureBugNeedsKeys,
  Settings::Misc::LxTextureBugLongHold,Settings::Misc::LxTextureBugGrabRange,Settings::Misc::LxTextureBugSearchMs,
  Settings::Misc::LxTextureBugHoldTicks,Settings::Misc::LxTextureBugHoldVariants,Settings::Misc::LumiaTextureBugSearchMs,
  Settings::Misc::LumiaAirStuck,Settings::Debug::TextureBugLog}{
  Settings::Misc::TextureBugType=lumia;Settings::Misc::TextureBugSilent=true;Settings::Misc::TextureBugChatLog=false;
  Settings::Misc::LumiaAirStuck=false;
  Settings::Misc::LxTextureBugAdvanced=o.advanced;Settings::Misc::LxTextureBugNeedsKeys=o.needs_keys;Settings::Misc::LxTextureBugLongHold=o.long_hold;
  Settings::Misc::LxTextureBugGrabRange=o.range;Settings::Misc::LxTextureBugSearchMs=float(allowance);Settings::Misc::LumiaTextureBugSearchMs=float(allowance);
  Settings::Misc::LxTextureBugHoldTicks=o.hold_ticks;Settings::Misc::LxTextureBugHoldVariants=o.hold_variants;Settings::Debug::TextureBugLog=false;
 }
 ~EdgeSettings(){std::tie(Settings::Misc::TextureBugType,Settings::Misc::TextureBugSilent,Settings::Misc::TextureBugChatLog,
  Settings::Misc::LxTextureBugAdvanced,Settings::Misc::LxTextureBugNeedsKeys,
  Settings::Misc::LxTextureBugLongHold,Settings::Misc::LxTextureBugGrabRange,Settings::Misc::LxTextureBugSearchMs,
  Settings::Misc::LxTextureBugHoldTicks,Settings::Misc::LxTextureBugHoldVariants,Settings::Misc::LumiaTextureBugSearchMs,
  Settings::Misc::LumiaAirStuck,Settings::Debug::TextureBugLog)=saved;}
};
struct BorrowWork {DecisionWork* previous=borrowed_work;explicit BorrowWork(DecisionWork& work){borrowed_work=&work;}~BorrowWork(){borrowed_work=previous;}};
}
void stage_edgesurf(){edge_before.copy_from(edge_solver);edge_staged=true;}
void resolve_edgesurf(bool selected){if(!edge_staged)return;edge_staged=false;if(!selected)edge_solver.copy_from(edge_before);}
bool edgesurf_continuation(unsigned actor,unsigned sequence){return edge_solver.published&&edge_solver.actor==actor&&edge_solver.sequence+1==sequence&&edge_solver.work.selected.quality>=2;}
void reset_edgesurf(){edge_solver.controller.Reset();edge_solver.published=edge_solver.have_context=edge_solver.have_root=false;edge_solver.actor=edge_solver.sequence=0;}
EdgeCandidate solve_edgesurf(CUserCmd* cmd,void* pawn,void* movement,void* controller,unsigned id,unsigned sequence,double allowance,bool reverse_brake){
 const Options o{}; // Mori Settings::Lumia::Runtime()->movement.texturebug = the texturebug defaults
 EdgeCandidate out;edge_solver.published=false;if(!cmd||allowance<.5)return out;
 allowance=std::clamp(allowance,.5,50.);const auto began=std::chrono::steady_clock::now();
 const std::array<std::uint32_t,7> settings={unsigned(o.advanced),unsigned(o.needs_keys),unsigned(o.long_hold),unsigned(o.hold_ticks),unsigned(o.hold_variants),float_key(o.range),unsigned(reverse_brake)};
 if(!edge_solver.have_context||id!=edge_solver.actor||settings!=edge_solver.options||(sequence<edge_solver.sequence))reset_edgesurf();
 const auto prior_work=edge_solver.work;const auto prior_root=edge_solver.root;const bool repeated=edge_solver.have_root&&edge_solver.root_sequence==sequence;
 edge_solver.allowance=allowance;edge_solver.actor=id;edge_solver.sequence=sequence;edge_solver.options=settings;edge_solver.have_context=true;
 edge_solver.work={};auto& work=edge_solver.work;BorrowWork borrow(work);EdgeSettings config(o,allowance);
 work.encoded=shared::velocity_encoding(pawn,work.coders);if(!work.encoded){out.reason="Seam velocity encoders unavailable";edge_solver.controller.Reset();return out;}
 source_move::Diagnostics sample;
 out.owns=source_move::reference(cmd,pawn,movement,controller,id,sequence,true,[&]{
  const auto key=start_identity();if(edge_solver.have_root&&edge_solver.root_sequence==sequence&&key!=edge_solver.root)edge_solver.controller.Reset();
  edge_solver.root=key;edge_solver.root_sequence=sequence;edge_solver.have_root=true;
  std::copy_n(host().root.origin,3,work.origin.begin());std::copy_n(host().root.velocity,3,work.velocity.begin());work.root_valid=true;
  edge_solver.controller.SolveCommand(cmd,true,false,true,reverse_brake);
  const bool owns=edge_solver.controller.IsActiveThisTick()&&!host().fault&&!host().operation_failed;
  if(owns){if(repeated&&work.evaluated==0&&key==prior_root&&prior_work.expected_valid){work=prior_work;}edge_solver.context=host();edge_solver.command_number=cmd->CommandNumber;}return owns;
 },sample);
 out.hit=out.owns&&edge_solver.controller.IsHitThisTick();out.holding=out.owns&&work.holding;
 out.forecast=out.owns&&work.expected_valid;out.quality=work.selected.quality;out.catch_in=work.selected.catch_tick;out.trials=sample.branches;
 out.reason=out.owns?"Texturebug-style seam plan":"No usable seam continuation";
 out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();edge_solver.published=out.owns;
 out.fault=sample.fault;if(sample.fault){reset_edgesurf();out.owns=out.hit=false;}return out;
}
bool replay_edgesurf(CUserCmd* cmd){
 if(!cmd||!edge_solver.published||cmd->CommandNumber!=edge_solver.command_number)return false;
 auto saved=host();host()=edge_solver.context;host().command=cmd;BorrowWork borrow(edge_solver.work);const Options o{};EdgeSettings settings(o,edge_solver.allowance);
 const source_move::MoveBase_t backup=source_move::CaptureMove(cmd);
 bool wrote=false;
 try{wrote=edge_solver.controller.ReplayCurrent(cmd);}catch(...){wrote=false;}
 if(!wrote||host().fault){wrote=false;source_move::RestoreMove(cmd,backup);}
 const bool fault=host().fault;host()=saved;host().fault|=fault;if(!wrote)edge_solver.published=false;return wrote;
}

// Mori ui::notifications::post; only AirStuck's "hit notification" turns it on (texturebug keeps its detections line)
void NotifyHit(const char *message)
{
    const std::string text=message?message:"";
    n_indicators::chat_print("<font color='#C8A2FF'>[botox]</font> <font color='#CCCCCC'>"+text+"</font>","[botox] "+text);
}

float JumpError()
{
    return SolacePort::Read<float>(reinterpret_cast<uintptr_t>(host().movement),SolacePort::Field("CCSPlayer_MovementServices","m_flAccumulatedJumpError"),0.f);
}

std::optional<int> JumpTick()
{
    const uint32_t offset=SolacePort::Field("CCSPlayer_MovementServices","m_nLastJumpTick");
    if(!host().movement||!offset)return std::nullopt;
    return SolacePort::Read<int>(reinterpret_cast<uintptr_t>(host().movement),offset,0);
}

// Mori: m_flMaxspeed, duck state, the active weapon's VData m_flMaxSpeed[m_weaponMode] and sv_maxspeed (AirStuck braking)
AirResponse ReadAirResponse(const prediction::State& state)
{
    const auto services=reinterpret_cast<uintptr_t>(host().movement);
    const auto pawn=reinterpret_cast<uintptr_t>(host().pawn);
    const uint32_t maxspeed=SolacePort::Field("CPlayer_MovementServices","m_flMaxspeed");
    const uint32_t ducked=SolacePort::Field("CCSPlayer_MovementServices","m_bDucked"),ducking=SolacePort::Field("CCSPlayer_MovementServices","m_bDucking");
    const uint32_t weapons=SolacePort::Field("C_BasePlayerPawn","m_pWeaponServices"),active=SolacePort::Field("CPlayer_WeaponServices","m_hActiveWeapon");
    const uint32_t subclass=SolacePort::Field("C_BaseEntity","m_nSubclassID"),mode_offset=SolacePort::Field("C_CSWeaponBase","m_weaponMode");
    const uint32_t speeds=SolacePort::Field("CCSWeaponBaseVData","m_flMaxSpeed");
    if(!services||!pawn||!maxspeed||!ducked||!ducking||!weapons||!active||!subclass||!mode_offset||!speeds)return {};
    const uintptr_t weapon_services=SolacePort::Read<uintptr_t>(pawn,weapons,0);
    if(!weapon_services)return {};
    auto* weapon=EntitySystem::GetEntityByHandle(C_BaseHandle(SolacePort::Read<uint32_t>(weapon_services,active,0xFFFFFFFFu)));
    if(!weapon)return {};
    const auto entity=reinterpret_cast<uintptr_t>(weapon);
    const uintptr_t data=SolacePort::Read<uintptr_t>(entity+subclass,8,0);
    const int mode=SolacePort::Read<int>(entity,mode_offset,-1);
    if(!data||mode<0||mode>1)return {};
    return air_response(SolacePort::Read<float>(services,maxspeed,NAN),host().airaccelerate,host().airmaxwish,state.surface_friction,state.stamina,state.duck,
        SolacePort::Read<bool>(services,ducked,false)||SolacePort::Read<bool>(services,ducking,false)||(state.flags&FL_DUCKING)!=0,
        MovementInternal::ConVarFloat("sv_maxspeed",NAN),SolacePort::Read<float>(data,speeds+4*uint32_t(mode),NAN));
}

bool CurrentHull(C_CSPlayerPawn* pawn,SolaceMove::Hull_t& out)
{
    const uint32_t collision=SolacePort::Field("C_BaseModelEntity","m_Collision");
    const uint32_t mins=SolacePort::Field("CCollisionProperty","m_vecMins");
    const uint32_t maxs=SolacePort::Field("CCollisionProperty","m_vecMaxs");
    if(!pawn||!collision||!mins||!maxs)return false;
    const auto base=reinterpret_cast<uintptr_t>(pawn)+collision;
    const Vector3D l=SolacePort::Ref<Vector3D>(base,mins),h=SolacePort::Ref<Vector3D>(base,maxs);
    const Vector3 lo{l.x,l.y,l.z},hi{h.x,h.y,h.z};
    for(int i=0;i<3;++i)if(!std::isfinite((&lo.m_x)[i])||!std::isfinite((&hi.m_x)[i])||(&lo.m_x)[i]>=(&hi.m_x)[i])return false;
    out.m_vecMins=lo;out.m_vecMaxs=hi;
    out.m_flExtX=(std::max)(std::fabs(lo.m_x),std::fabs(hi.m_x));
    out.m_flExtY=(std::max)(std::fabs(lo.m_y),std::fabs(hi.m_y));
    return out.m_flExtX<=64&&out.m_flExtY<=64&&hi.m_z-lo.m_z<=128;
}

bool replay(CUserCmd* cmd)
{
    bool head_wrote=false;
    if(solace_port::finish_head_stuck(cmd,head_wrote))return head_wrote;
    if(!have_published||!cmd||cmd->CommandNumber!=published_command)return false;
    auto saved=host();host()=published;host().command=cmd;
    const source_move::MoveBase_t backup=source_move::CaptureMove(cmd);
    bool wrote=false;
    if(!host().operation_failed)
    {
        try{wrote=GetTextureBug()->ReplayCurrent(cmd);}catch(...){wrote=false;}
        if(!wrote||host().fault){wrote=false;source_move::RestoreMove(cmd,backup);}
    }
    const bool fault=host().fault;host()=saved;host().fault|=fault;
    if(!wrote)have_published=false;
    return wrote;
}
}

namespace MovementInternal
{
	void TextureBug(CUserCmd* pCommand, const PreState&)
	{
		namespace tb = mori::movement::texturebug;
		TextureBugActive = false;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		// Mori CMovement::run: one texturebug::run for both binds, AirStuck's options when its bind is on
		const bool texture_active = Variables::Misc::TextureBug && Variables::Misc::TextureBugKey.IsActive();
		const bool airstuck_active = MoriAs::Enabled && MoriAs::Key.IsActive();
		if (!(texture_active || airstuck_active) || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd || !pPawn || !pController || !pPawn->IsEntityAlive())
		{
			tb::reset();
			return;
		}

		// Mori: pixelsurf and edgebug own the command before Texturebug (solace_port::yield drops the published head stuck)
		if (EdgeBugActive || PixelSurfActive || PixelRecodeActive || EdgeAssistMoves(pCommand->CommandNumber))
		{
			mori::movement::solace_port::drop_head_stuck();
			return;
		}

		const uintptr_t services = SolacePort::Read<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), SolacePort::Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		if (!services)
		{
			tb::reset();
			return;
		}

		tb::Options o;
		o.enabled = true;
		o.search_ms = std::isfinite(MoriTb::SearchMs) ? std::clamp(MoriTb::SearchMs, 0.5f, 50.f) : 7.9f;
		o.auto_crouch = MoriTb::AutoCrouch;
		o.diagnostics = MoriTb::Diagnostics;
		if (airstuck_active)
		{
			// Mori texturebug::airstuck_options
			o = tb::Options{};
			o.stationary = true;
			o.silent = MoriAs::Silent;
			o.auto_crouch = false;
			o.hit_notification = MoriAs::HitNotification;
			o.search_ms = std::isfinite(MoriAs::SearchMs) ? std::clamp(MoriAs::SearchMs, 0.5f, 50.f) : 7.9f;
		}

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const unsigned actor = static_cast<unsigned>(pawn ^ (pawn >> 32));
		bool hit = false;
		TextureBugActive = tb::run(pCommand, pPawn, reinterpret_cast<void*>(services), pController, actor, pCommand->CommandNumber, true, o, hit);
		if (hit)
			TextureBugHitAt = GetTickCount64();
	}

	// the published input again over what ran after the texturebug (Mori's later frames of a command: ReplayCurrent)
	bool WriteTextureBug(CUserCmd* pCommand)
	{
		if (!TextureBugActive || !pCommand || !(Variables::Misc::TextureBug || MoriAs::Enabled))
			return false;

		if (!mori::movement::texturebug::replay(pCommand))
			return false;

		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}

	// Mori draw() renders only the archived Luxeware route (type 1); Lumia draws nothing
	void DrawTextureBug()
	{
	}
}
