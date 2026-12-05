#pragma once
#include "planner.h"
#include "host.h"
#include <cstdio>
#include <string>
namespace mori::movement::fr::diagnostic
{
enum class Kind {Begin,Observe,Decision,Published,Yield,End};
struct Row
{
    std::uint64_t id{},attempt{};unsigned sequence{},actor{};
    Kind kind=Kind::Decision;std::string map,reason,search_reason,prediction_reason,catalog_reason;
    bool state_valid{},expected_valid{},target_valid{},published{},truncated{},physical_space{};
    prediction::State state{},expected{};Target target{};Action action{};End plan_end=End::none;
    Vec half{};
    unsigned callback{},skipped{},catalog_faces{},catalog_candidates{};bool approach{},crouch_jump{},sides_only{},side_active{},reapplied{};
    int bind_key{},bind_mode{};
    unsigned side_fronts{},side_probes{},side_hits{},side_wrong_normal{},side_blocked{},side_candidates{};
    std::array<std::uint64_t,3> input{},native{},output{},pb{};
    std::uint64_t native_before{},encoding_previous{};bool prepared{};
    std::array<float,4> jump_when{};std::array<bool,4> jump_pressed{};unsigned jump_events{};
    unsigned steps{},traces{},targets{},measured{},rejected{},horizon{},subticks{};
    float position_error{},velocity_error{},view_pitch{},view_yaw{},first_pitch{},first_yaw{},gap{};
    double milliseconds{};
};
// botox: Mori's bounded jsonl journal + "Fireman logs" window -> throttled [fireman] MESSAGE_INFO lines (attempt,
// stage, reason, state, target, action). Same attempt state machine; command thread only, so no lock and no storage.
class Journal
{
    std::uint64_t attempts_{},current_{};unsigned last_observed_{},ground_commands_{};
    bool enabled_{},held_{},air_seen_{},ladder_seen_{},complete_{};
    Row context_{};std::string last_reason_;ULONGLONG last_line_{};
    void append(Row row)
    {
        row.attempt=current_;if(row.map.empty())row.map=context_.map;
        if(!row.actor)row.actor=context_.actor;
        if(row.kind==Kind::Observe)return;
        const ULONGLONG now=GetTickCount64();
        const bool fresh=row.kind==Kind::Begin||row.kind==Kind::End||row.reason!=last_reason_;
        if(!fresh&&now-last_line_<500)return;
        last_reason_=row.reason;last_line_=now;
        MESSAGE_INFO("%s",line(row).c_str());
    }
    void finish(const char *reason)
    {
        if(!current_)return;Row row=context_;row.kind=Kind::End;row.reason=reason;append(row);current_=0;complete_=true;
    }
    void start()
    {
        current_=++attempts_;air_seen_=ladder_seen_=false;ground_commands_=0;complete_=false;
        Row row=context_;row.kind=Kind::Begin;row.reason="Fireman attempt started";append(row);
    }
public:
    static const char *kind(Kind k)
    {
        switch(k){case Kind::Begin:return "begin";case Kind::Observe:return "observed";case Kind::Decision:return "decision";case Kind::Published:return "published";case Kind::Yield:return "yield";default:return "end";}
    }
    static std::string line(const Row &r)
    {
        char text[640];
        std::snprintf(text,sizeof(text),"[fireman] attempt %llu cmd %u %s: %s%s%s | z %.2f vz %.2f type %u ground %d | target %s bottom %.2f floor %s%.2f side %d gap %.1f | action f%d l%d jump%d duck%d yaw %.1f | plan %d%s | %u targets %u measured %u rejected %u skipped | %u steps %u traces %.3f ms%s%s",
            static_cast<unsigned long long>(r.attempt),r.sequence,kind(r.kind),r.reason.c_str(),r.search_reason.empty()?"":" / ",r.search_reason.c_str(),
            r.state.origin[2],r.state.velocity[2],unsigned(r.state.actual_move_type),int(ground(r.state)),
            r.target_valid?(r.target.native_ladder?"native":"hint"):"none",r.target.bottom,r.target.floor_known?"":"unknown ",r.target.floor_z,int(r.target.side),r.gap,
            r.action.forward,r.action.left,r.action.jump,int(r.action.duck),r.action.yaw,int(r.plan_end),r.truncated?" truncated":"",
            r.targets,r.measured,r.rejected,r.skipped,r.steps,r.traces,r.milliseconds,
            r.prediction_reason.empty()?"":" | prediction: ",r.prediction_reason.c_str());
        std::string result=text;
        if(r.side_active)
        {
            char side[160];std::snprintf(side,sizeof(side)," | sides: %u fronts %u probes %u hits %u wrong normals %u blocked %u candidates",
                r.side_fronts,r.side_probes,r.side_hits,r.side_wrong_normal,r.side_blocked,r.side_candidates);
            result+=side;
        }
        return result;
    }
    void begin(bool enabled,bool held,unsigned actor,unsigned sequence,const std::string &map)
    {
        if(current_&&(actor!=context_.actor||map!=context_.map))finish("Actor or map changed; attempt interrupted");
        context_.actor=actor;context_.sequence=sequence;context_.map=map;
        enabled_=enabled;
        if(!enabled||!held){finish(enabled?"Bind released; attempt ended":"Diagnostics disabled; attempt ended");held_=held;return;}
        if(!held_||(!current_&&!complete_))start();held_=held;
    }
    void observe(Row row)
    {
        if(!enabled_||!held_)return;
        context_=row;context_.kind=Kind::Observe;
        if(!current_&&complete_&&!ground(row.state)&&row.state.velocity[2]<-1)start();
        if(!current_)return;
        append(context_);
        if(last_observed_==row.sequence)return;last_observed_=row.sequence;
        air_seen_|=!ground(row.state);ladder_seen_|=ladder(row.state);
        if(ladder_seen_&&!ladder(row.state)&&!ground(row.state)&&row.state.velocity[2]>20)
        {finish("Upward exit observed after ladder; review trace for full maneuver");return;}
        if(ground(row.state)&&air_seen_&&!ladder(row.state))
        {if(++ground_commands_>=24)finish(ladder_seen_?"Grounded after ladder; no upward exit observed":"Landed without an observed ladder catch");}
        else ground_commands_=0;
    }
    void record(Row row)
    {
        if(enabled_&&current_)append(std::move(row));
    }
    void end(const char *reason)
    {finish(reason);held_=false;}
};
inline Journal journal;
}
