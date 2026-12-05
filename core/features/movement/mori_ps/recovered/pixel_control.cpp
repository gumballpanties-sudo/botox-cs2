#include "pixel_control.h"
#include "replay.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <string>

namespace mori::movement::pixelsurf::recovered
{
namespace
{
void describe_edge(PixelStatus &status,const PixelResult &result)
{
    status.edge=selected_edge(result);status.selected_edge=status.edge.valid;
    status.edge_normal[0]=status.edge.nx;status.edge_normal[1]=status.edge.ny;
    status.edge_point[0]=status.edge.anchor.x;status.edge_point[1]=status.edge.anchor.y;status.edge_point[2]=status.edge.anchor.z;
    status.target=result.read<Vec3>(0xb8);status.predicted_arrival=true;
}
}
void normalize(PixelSettings &s) noexcept
{
    const auto bound=[](float v,float lo,float hi,float fallback)
    {return std::isfinite(v)?std::clamp(v,lo,hi):fallback;};
    s.cpp_backend=false; // Archived after in-game failure; profiles cannot enable it.
    s.search_angle=bound(s.search_angle,0,180,45);
    s.minimum_speed=0;s.grab_range=512;
    s.crouch_if_needed=true;
    s.only_with_keys=s.no_braking=s.reverse_at_end=false;
    s.search_steps=std::clamp(s.search_steps,1,128);
    s.cpu_ms=bound(s.cpu_ms,.2f,8.f,4.f);s.intervals=std::clamp(s.intervals,64,4096);
}
PixelOptions pixel_options(const PixelSettings &source) noexcept
{
    auto s=source;normalize(s);PixelOptions out;
    out.write<float>(0,s.search_angle);out.write<float>(4,s.minimum_speed);out.write<int>(8,s.search_steps);
    out.write<std::uint8_t>(0xc,s.crouch_if_needed);out.write<std::uint8_t>(0xd,s.strafe_to_edge);
    out.write<std::uint8_t>(0xe,s.only_edges_ahead);out.write<std::uint8_t>(0xf,s.speed_boost);
    // The donor's 512 endpoint is its no-distance-limit value.
    out.write<float>(0x14,s.grab_range<512?s.grab_range:0);
    out.write<std::uint8_t>(0x18,s.only_with_keys);out.write<std::uint8_t>(0x19,s.no_braking);
    out.write<std::uint8_t>(0x1a,s.reverse_at_end);return out;
}
void PixelControl::reset() noexcept
{
#if 0 // C++ comparison backend retained for future investigation, not shipped.
    cpp_.reset();using_cpp_=false;
#endif
    approach_={};always_mode_=always_published_=always_approaching_=false;
    search_.reset();cache_={};surfaces_={};result_={};observed_={};status_={};
    sequence_=tick_=-1;initialized_=selected_=false;original_={};published_={};
    refresh_tried_=false;refresh_input_={};negative_outcome_=0;
    state_={};rules_={};options_={};radius_=0;failure_.clear();
}
bool PixelControl::observe(const ModelState &state,int sequence,int tick,float gravity,float radius)
{
    auto &next=observed_[static_cast<unsigned>(sequence)&63];
    const auto previous=observed_[static_cast<unsigned>(sequence-1)&63];
    next={sequence,tick,state.read<Vec3>(0),state.read<Vec3>(0xc),(state.read<unsigned>(0x24)&1)==0,false};
    if(previous.sequence!=sequence-1||previous.tick+1!=tick)return true;
    // D2D1D0's adjacent command observations: the native tick identifies the
    // completed interval, independent of the command sequence used by plans.
    ValueBlock<0x3c> record;record.write<int>(0,previous.tick);record.write<float>(4,1);
    record.write<Vec3>(8,previous.origin);record.write<Vec3>(0x14,previous.velocity);
    record.write<Vec3>(0x20,next.origin);record.write<Vec3>(0x2c,next.velocity);
    record.write<std::uint8_t>(0x38,1);record.write<std::uint8_t>(0x39,next.airborne);
    record.write<std::uint8_t>(0x3a,previous.selected);
    if(!cache_.read<std::uint8_t>(0x28f))return true;
    const auto &p=previous.origin;
    const auto distance=[&](const std::byte *surface)
    {
        const auto get=[&](unsigned offset){float v;std::memcpy(&v,surface+offset,4);return v;};
        return ((p.y-get(0x10))*get(4)+(p.x-get(0xc))*get(0))-(std::fabs(get(0))+std::fabs(get(4)))*radius;
    };
    const auto suitable=[&](const std::byte *surface)
    {
        const auto get=[&](unsigned offset){float v;std::memcpy(&v,surface+offset,4);return v;};
        const float d=distance(surface),along=p.y*get(0)-get(4)*p.x;
        const float z=(along-get(0x28))*get(0x24)+get(0x14);
        return d>=-.01f&&d<=.05f&&z-2<p.z&&p.z<z+24;
    };
    // D25FE0: prefer the plan's own plane; otherwise choose the nearest
    // matching freshly collected edge. Null retains native fallback detection.
    const std::byte *surface=cache_.bytes.data()+4;
    if(!suitable(surface))
    {
        surface=nullptr;float best=1e9f;
        const auto count=std::min(surfaces_.read<unsigned>(0x1200),64u);
        for(unsigned i=0;i<count;++i)
        {
            const auto *candidate=surfaces_.bytes.data()+i*0x48;
            if(candidate[0x18]!=std::byte{1}||!suitable(candidate))continue;
            const auto d=std::fabs(distance(candidate));
            if(d<best){best=d;surface=candidate;}
        }
    }
    return search_.observe(cache_,record,surface,gravity,radius);
}
bool PixelControl::select_always(TraceContext &trace,TraceContext &surface_trace,const ModelRules &rules,
    const ModelState &state,const CommandFrame &command,const PixelSettings &settings,int sequence,int tick,
    float radius,bool repeated,void *user,bool (*commit)(void *,const CommandFrame &),Admission admission)
{
    using Clock=ProfileScope::Clock;const auto started=Clock::now();
    const auto elapsed=[&]{return std::chrono::duration<double,std::milli>(Clock::now()-started).count();};
    const auto options=pixel_options(settings);
    const bool same_root=repeated&&state_.bytes==state.bytes&&rules_.bytes==rules.bytes&&options_.bytes==options.bytes&&radius_==radius;
    const bool reserve=same_root&&approach_.locked&&
        (!(admission.remaining_ms>0)||!admission.remaining_queries)&&admission.refresh_ms>0&&admission.refresh_queries&&
        (!refresh_tried_||input_changes(command,refresh_input_)!=0);
    const double allowance=reserve?admission.refresh_ms:std::min(double(settings.cpu_ms),admission.remaining_ms);
    const unsigned query_limit=reserve?admission.refresh_queries:admission.remaining_queries;
    struct ReserveAccount {PixelStatus &status;bool active;Clock::time_point start;
        ~ReserveAccount(){if(active){status.refresh_ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();status.refresh_queries=status.intervals;status.refresh_accepted=status.owns?1:0;status.refresh_result=status.owns?1:2;}}}
        reserve_account{status_,reserve,started};
    const auto remaining=[&]{return std::max(0.,allowance-elapsed());};
    const auto queries=[&]{return status_.intervals<query_limit?query_limit-status_.intervals:0u;};
    const auto show_lock=[&]{
        status_.approaching=approach_.locked;
        status_.edge=approach_.edge;status_.selected_edge=approach_.locked;
        status_.edge_normal[0]=approach_.edge.nx;status_.edge_normal[1]=approach_.edge.ny;
        status_.edge_point[0]=approach_.edge.anchor.x;status_.edge_point[1]=approach_.edge.anchor.y;status_.edge_point[2]=approach_.edge.anchor.z;
        status_.predicted_arrival=false;
    };
    const auto unavailable=[&](const char *message){const std::string detail(search_.error());reset();failure_=message;
        if(!detail.empty()){failure_+=": ";failure_+=detail;}status_.reason=failure_.c_str();return false;};
    // Exact/checked rebasing of an already accepted command costs no new broad
    // search. Fresh geometry/inputs never inherit a budget-denied negative plan.
    if(same_root&&always_published_&&
       (same_movement(command,original_,true)||same_movement(command,published_,true))){
        CommandFrame replay;
        if(replay_command(published_,command,replay)){
            bool equivalent=true;
            if(input_changes(replay,published_)){ModelState old,next;
                equivalent=search_.simulate(trace,rules,state,published_,old)&&search_.simulate(trace,rules,state,replay,next)&&same_endpoint(old,next);}
            if(equivalent&&commit(user,replay)){
                published_=replay;status_.owns=true;status_.approaching=always_approaching_;status_.predicting=!status_.hit;status_.decision=2;
                if(always_approaching_)show_lock();else describe_edge(status_,result_);
                status_.reason=always_approaching_?"Always strafe: checked approach replay":"Always strafe: checked surf replay";return true;
            }
        }
    }
    if(reserve){refresh_tried_=true;refresh_input_=command;status_.refresh_attempts=1;}
    always_published_=false;original_=command;state_=state;rules_=rules;options_=options;radius_=radius;
    if(!(remaining()>0)||!queries()){show_lock();status_.budget_limited=true;status_.reason="Always strafe: command allowance exhausted";return false;}
    if(!reserve){PixelStats geometry;
    {ProfileScope timer(status_.profile.enabled,status_.profile.geometry_ms);
        if(!search_.collect(surface_trace,rules,state,command,options,sequence,radius,surfaces_,geometry,queries(),std::min(1.25,remaining())))
            return unavailable("Always strafe: geometry unavailable");}
    status_.queries=geometry.read<unsigned>(0x2c);status_.intervals=geometry.read<unsigned>(0xc);}
    status_.surfaces=surfaces_.read<unsigned>(0x1200);
    if(!approach_.choose(surfaces_,state.read<Vec3>(0),radius)){
        status_.reason="Always strafe: no eligible edge";return false;
    }
    show_lock();PixelSurfaces confined=surfaces_;approach_.restrict_to_edge(confined);
    if(cache_.read<std::uint8_t>(0x28f)){
        PixelSurface old;std::memcpy(old.bytes.data(),cache_.bytes.data()+4,0x48);
        if(!same_edge(approach_.edge,surface_edge(old))){search_.clear(cache_);status_.hit=false;}
    }
    float time{};const auto goal=approach_.goal(state,rules,radius,time);status_.target=edge_projection(approach_.edge,goal);
    const auto origin=state.read<Vec3>(0),velocity=state.read<Vec3>(0xc);
    const float ax=(goal.x-origin.x)/time-velocity.x,ay=(goal.y-origin.y)/time-velocity.y;
    const float yaw=command.yaw*.017453292519943295f,cs=std::cos(yaw),sn=std::sin(yaw);
    const float relative_forward=ax*cs+ay*sn,relative_left=ay*cs-ax*sn,length=std::hypot(ax,ay);
    const auto quantize=[&](float v){return length>1e-5f&&std::fabs(v)/length>.38268343f?(v>0?1:-1):0;};
    std::array<std::array<int,2>,11> candidates{{{quantize(relative_forward),quantize(relative_left)},
        {approach_.forward,approach_.left},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1},{0,-1},{1,-1},{0,0}}};
    bool seen[3][3]{};CommandFrame fallback;bool have_fallback=false;float best=std::numeric_limits<float>::infinity();
    const auto approaching=Clock::now();const double approach_ms=std::min(.5,remaining()*.25);
    for(auto move:candidates){
        if(seen[move[0]+1][move[1]+1])continue;seen[move[0]+1][move[1]+1]=true;
        if(!(remaining()>0)||!queries()||std::chrono::duration<double,std::milli>(Clock::now()-approaching).count()>=approach_ms)break;
        CommandFrame trial;ModelState next;if(!approach_command(state,command,move[0],move[1],trial))continue;
        const auto before=trace.trace_count;
        const bool ok=search_.simulate(trace,rules,state,trial,next);status_.intervals+=trace.trace_count-before;++status_.profile.models;
        if(!ok)return unavailable("Always strafe: approach model unavailable");
        if(!next.read<std::uint8_t>(0x128)||(next.read<unsigned>(0x24)&1))continue;
        const auto p=next.read<Vec3>(0),v=next.read<Vec3>(0xc);const float t=std::max(.015625f,time-.015625f);
        const float nx=approach_.edge.nx,ny=approach_.edge.ny,n=std::hypot(nx,ny);
        const float dx=p.x+v.x*t-goal.x,dy=p.y+v.y*t-goal.y;
        const float score=std::fabs((dx*nx+dy*ny)/n)+.3f*std::fabs((dy*nx-dx*ny)/n);
        if(std::isfinite(score)&&score<best-1e-5f){best=score;fallback=trial;have_fallback=true;approach_.forward=move[0];approach_.left=move[1];}
    }
    const double search_ms=remaining()-std::min(.25,allowance*.15);
    if(search_ms>0&&queries()){
        if(!search_.release(result_))return unavailable("Always strafe: prior result unavailable");
        PixelStats stats;bool continuing{};
        if(!search_.plan_locked(trace,rules,state,command,options,sequence,radius,cache_,confined,result_,stats,continuing,queries(),search_ms,&status_.profile))
            return unavailable("Always strafe: locked search unavailable");
        status_.intervals+=stats.read<unsigned>(0xc);status_.admission_rejections+=stats.read<unsigned>(0x30);
        if(result_.read<std::uint8_t>(0xfe4)&&same_edge(approach_.edge,selected_edge(result_))){
            CommandFrame output;
            if(!search_.publish(state,command,result_,output)||!search_.retain(cache_,result_,sequence,tick,continuing))
                return unavailable("Always strafe: locked plan preparation failed");
            if(!commit(user,output)){search_.clear(cache_);status_.reason="Always strafe: surf command failed New validation";return false;}
            published_=output;selected_=always_published_=true;always_approaching_=status_.approaching=false;
            observed_[static_cast<unsigned>(sequence)&63].selected=true;describe_edge(status_,result_);
            status_.owns=true;status_.predicting=!status_.hit;status_.reason="Always strafe: checked surf plan on locked edge";return true;
        }
    }
    selected_=false;search_.clear(cache_);if(!search_.error().empty())return unavailable("Always strafe: cache unavailable");
    status_.hit=false;status_.search_incomplete=true;
    if(!have_fallback){status_.reason="Always strafe: locked edge, no valid approach command";return false;}
    if(!commit(user,fallback)){status_.reason="Always strafe: approach failed New validation";return false;}
    published_=fallback;always_published_=always_approaching_=true;status_.owns=status_.approaching=status_.predicting=true;
    observed_[static_cast<unsigned>(sequence)&63].selected=true;
    status_.search_outcome=4;status_.decision=7;
    status_.reason="Always strafe: approaching locked edge, no surf plan";return true;
}
bool PixelControl::select(TraceContext &trace,TraceContext &surface_trace,const ModelRules &rules,
    const NativeSnapshot &native,const ModelState &state,const CommandFrame &command,const PixelSettings &settings,
    int sequence,int tick,void *user,bool (*commit)(void *,const CommandFrame &),Admission admission)
{
#if 0 // User disabled the unsuccessful C++ comparison backend.
    if(settings.cpp_backend!=using_cpp_)reset();
    using_cpp_=settings.cpp_backend;
    if(using_cpp_){
        if(sequence<0||tick<1||!commit){reset();return false;}
        const bool selected=cpp_.select(trace,surface_trace,rules,native,state,command,settings,sequence,tick,user,commit,admission);
        status_=cpp_.status();return selected;
    }
#endif
    const bool always=settings.strafe_to_edge&&settings.always_strafe;
    if(always!=always_mode_)reset();
    if(sequence<0||tick<1||!commit){reset();return false;}
    if(sequence_<0||sequence<sequence_||sequence>sequence_+1||tick<tick_||tick>tick_+1)reset();
    always_mode_=always;
    const bool repeated=sequence==sequence_;status_={};
    if(!repeated)refresh_tried_=false;
    status_.profile.enabled=admission.profiling;
    const auto unavailable=[&](const char *stage)
    {
        const std::string detail=std::string(search_.error());
        reset();failure_=stage;
        if(!detail.empty()){failure_+=": ";failure_+=detail;}
        status_.reason=failure_.c_str();return false;
    };
    if(!initialized_)
    {
        if(!search_.initialize())
        {failure_=std::string(search_.error());status_.reason=failure_.c_str();return false;}
        search_.clear(cache_);initialized_=true;
    }
    float radius{};
    if(!search_.hull_radius(native,rules,radius))
    {failure_=std::string(search_.error());status_.reason=failure_.c_str();return false;}
    if(!repeated&&!observe(state,sequence,tick,rules.read<float>(0)*state.read<float>(0x5c)*.015625f,radius))
    {return unavailable("pixel feedback unavailable");}
    sequence_=sequence;tick_=tick;
    status_.hit=cache_.read<std::uint8_t>(0x28f)&&cache_.read<std::uint8_t>(0x290)&&cache_.read<int>(0x230)>0;
    if((state.read<unsigned>(0x24)&1)||!state.read<std::uint8_t>(0x128))
    {search_.clear(cache_);selected_=false;approach_={};always_published_=false;status_.hit=false;status_.reason="not airborne";return false;}
    if(always)return select_always(trace,surface_trace,rules,state,command,settings,sequence,tick,radius,repeated,user,commit,admission);
    const auto options=pixel_options(settings);
    if(repeated)
    {
        status_.changed_fields=input_changes(command,original_);
        if(state_.bytes!=state.bytes)status_.changed_fields|=root_changed;
        if(rules_.bytes!=rules.bytes)status_.changed_fields|=rules_changed;
        if(options_.bytes!=options.bytes)status_.changed_fields|=options_changed;
        if(radius_!=radius)status_.changed_fields|=hull_changed;
        status_.decision=4;
    }
    if(repeated&&state_.bytes==state.bytes&&rules_.bytes==rules.bytes&&options_.bytes==options.bytes&&radius_==radius)
    {
        // Refresh the SAME known edge under changed input before reacquisition.
        // Work on a deep private cache clone: D2D330 mutates even on failure.
        const auto refresh=[&]()->int
        {
            if(!selected_||!cache_.read<std::uint8_t>(0x28f)||!(admission.refresh_ms>0)||!admission.refresh_queries||
               (refresh_tried_&&input_changes(command,refresh_input_)==0))return 0;
            refresh_tried_=true;refresh_input_=command;++status_.refresh_attempts;
            ProfileScope total(true,status_.refresh_ms);
            PixelCache shadow;PixelResult next;PixelStats refresh_stats;
            const auto discard=[&]{if(search_.release(next))search_.clear(shadow);};
            if(!search_.copy_cache(cache_,shadow))return -1;
            bool ok=false;
            {ProfileScope timing(status_.profile.enabled,status_.profile.continuation_ms);++status_.profile.continuations;
                ok=search_.continue_search(trace,rules,state,command,options,sequence,shadow,next,refresh_stats,
                    admission.refresh_queries,admission.refresh_ms,radius);}
            status_.refresh_queries=refresh_stats.read<unsigned>(0xc);
            status_.admission_rejections+=refresh_stats.read<unsigned>(0x30);
            status_.profile.models+=refresh_stats.read<unsigned>(0x14);
            if(!ok&&!search_.error().empty())return -1; // A component fault frees ALL owned blocks.
            if(!ok||!next.read<std::uint8_t>(0xfe4))
            {status_.refresh_result=1;discard();return search_.error().empty()?0:-1;}
            CommandFrame output;bool prepared=false;
            {ProfileScope timing(status_.profile.enabled,status_.profile.synthesis_ms);prepared=search_.publish(state,command,next,output);}
            if(!prepared){status_.refresh_result=2;discard();return search_.error().empty()?0:-1;}
            {ProfileScope timing(status_.profile.enabled,status_.profile.retain_ms);prepared=search_.retain(shadow,next,sequence,tick,true);}
            if(!prepared){if(search_.error().empty())discard();return -1;}
            // All potentially allocating preparation finishes before publication.
            if(!search_.release(result_))return -1;
            search_.clear(cache_);if(!search_.error().empty())return -1;
            cache_=shadow;shadow={};result_=next;next={};
            if(!commit(user,output)){search_.clear(cache_);selected_=false;status_.refresh_result=3;return -2;}
            original_=command;published_=output;selected_=true;observed_[static_cast<unsigned>(sequence)&63].selected=true;
            status_.refresh_accepted=1;status_.refresh_result=4;status_.decision=6;
            status_.owns=true;status_.predicting=!status_.hit;status_.reason="checked known-edge refresh";
            describe_edge(status_,result_);return 1;
        };
        const auto refresh_result=[&](int result)->int{
            if(result==-1){unavailable("known-edge refresh unavailable");return -1;}
            if(result==-2){status_.reason="known-edge refresh failed New validation";return -1;}
            return result;
        };
        // Recognize both exact semantic inputs before ignoring view for replay.
        // Our own generated silent-yaw phases are not a fresh mouse update.
        const bool meaningful=!same_movement(command,original_)&&!same_movement(command,published_);
        if(meaningful){const int result=refresh_result(refresh());if(result)return result>0;}
        // The engine can ask for the same command again with our previous
        // output already present. Never apply relative subticks twice. If a
        // different owner/input changed it, relinquish this command instead.
        CommandFrame replay;
        const auto checked_replay=[&]
        {
            if(!replay_command(published_,command,replay))return false;
            if(input_changes(replay,published_))
            {
                ProfileScope timing(status_.profile.enabled,status_.profile.replay_check_ms);
                ModelState previous,next;
                if(!search_.simulate(trace,rules,state,published_,previous)||!search_.simulate(trace,rules,state,replay,next)||!same_endpoint(previous,next))
                {status_.decision=5;status_.changed_fields|=256;return false;}
            }
            return commit(user,replay);
        };
        if(selected_&&(same_movement(command,original_,settings.strafe_to_edge)||same_movement(command,published_,settings.strafe_to_edge))&&
           checked_replay())
        {published_=replay;status_.decision=2;status_.owns=true;status_.predicting=!status_.hit;status_.reason="replayed checked input";
            describe_edge(status_,result_);return true;}
        if(selected_&&!status_.refresh_attempts){const int result=refresh_result(refresh());if(result)return result>0;}
        if(!selected_&&same_movement(command,original_))
        {status_.decision=1;status_.search_outcome=negative_outcome_;status_.search_incomplete=negative_outcome_>=2;
            status_.reason=negative_outcome_>=2?"reused interrupted search; frontier unavailable":"reused unresolved negative search";return false;}
        // CreateMove may rebuild one command several times as mouse/input
        // changes. The donor keys its result by input as well as command index.
        // A changed input needs a new checked plan, not a forced inactive frame.
    }
    // Replays above remain validated even when acquisition spent its allowance.
    // A changed movement tape may use the command's remainder, never a new cap.
    const auto remaining_ms=std::min(double(settings.cpu_ms),admission.remaining_ms);
    const auto remaining_queries=std::min(unsigned(settings.intervals),admission.remaining_queries);
    if(!(remaining_ms>0)||remaining_queries==0)
    {status_.decision=3;status_.budget_limited=true;status_.reason="command search allowance exhausted";return false;}
    original_=command;state_=state;rules_=rules;options_=options;radius_=radius;
    if(!search_.release(result_))
    {return unavailable("previous pixel result unavailable");}
    PixelStats stats;bool continuing{};
    PlanProfile plan_profile;plan_profile.enabled=admission.profiling;
    const auto start=ProfileScope::Clock::now();
    const bool planned=search_.plan(trace,surface_trace,rules,state,command,options,sequence,radius,
                     cache_,surfaces_,result_,stats,continuing,remaining_queries,remaining_ms,nullptr,&plan_profile);
    const double elapsed=std::chrono::duration<double,std::milli>(ProfileScope::Clock::now()-start).count();
    add_profile(status_.profile,plan_profile);
    if(!planned)
    {return unavailable("pixel search unavailable");}
    status_.intervals=stats.read<unsigned>(0xc);status_.surfaces=surfaces_.read<unsigned>(0x1200);
    status_.queries=stats.read<unsigned>(0x2c);selected_=false;
    status_.admission_rejections+=stats.read<unsigned>(0x30);
    status_.search_outcome=status_.admission_rejections?2:(status_.intervals>=remaining_queries||elapsed>=remaining_ms?3:1);
    status_.search_incomplete=status_.search_outcome>=2;
    if(!result_.read<std::uint8_t>(0xfe4))
    {negative_outcome_=status_.search_outcome;status_.reason=status_.search_incomplete?"search limited without a plan":"no plan returned; completion unknown";return false;}
    status_.search_outcome=0;status_.search_incomplete=false;negative_outcome_=0;
    // The selected result wraps its edge in a four-byte header. Do not draw an
    // arbitrary collected surface when the planner has not selected a result.
    describe_edge(status_,result_);
    CommandFrame output;
    bool published=false;{ProfileScope timing(status_.profile.enabled,status_.profile.synthesis_ms);published=search_.publish(state,command,result_,output);}
    if(!published)
    {status_.reason="pixel command rejected";return false;}
    bool retained=false;{ProfileScope timing(status_.profile.enabled,status_.profile.retain_ms);retained=search_.retain(cache_,result_,sequence,tick,continuing);}
    if(!retained)
    {return unavailable("pixel continuation unavailable");}
    // Cache construction may allocate. Finish it before touching live input;
    // a failed allocation must never leave a half-owned command behind.
    if(!commit(user,output))
    {search_.clear(cache_);status_.reason="pixel command rejected";return false;}
    original_=command;published_=output;
    observed_[static_cast<unsigned>(sequence)&63].selected=true;selected_=true;
    status_.owns=true;status_.predicting=!status_.hit;status_.target=result_.read<Vec3>(0xb8);
    status_.reason=continuing?"checked pixel continuation":"checked pixel approach";return true;
}
} // namespace mori::movement::pixelsurf::recovered
