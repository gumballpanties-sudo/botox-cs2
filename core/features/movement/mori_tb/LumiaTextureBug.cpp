#include "CTextureBug.hpp"
#include "adapter.h"
#include <algorithm>
#include <cmath>

namespace mori::movement::texturebug
{
namespace {
// Keep the old pool, including its known-good opening inputs, and interleave
// at most four distinct stance alternatives before late refinement entries.
// The native evaluation/step/time limits are unchanged.
template<class Context,class Input,std::size_t N,class Key>
int mix_stances(const Context& ctx,const Input& seed,const Input& feedback,
                std::array<Input,N>& out,int count,Key key) {
    if(!ctx.m_bStanceSearch)return count;
    std::array<Input,4> extra{};int size=0;
    const auto add=[&](Input input) {
        if(input.m_bOriginal)return;
        for(int i=0;i<count;++i)if(key(out[i])==key(input))return;
        for(int i=0;i<size;++i)if(key(extra[i])==key(input))return;
        if(size<int(extra.size()))extra[size++]=input;
    };
    for(const auto& input:{seed,feedback}) {
        auto crouch=input;crouch.m_bCrouch=true;crouch.m_bStand=false;add(crouch);
        if(ctx.m_AirResponse.duck>0||(ctx.m_Base.m_nButtons[0]&IN_DUCK)||input.m_bCrouch) {
            auto stand=input;stand.m_bCrouch=false;stand.m_bStand=true;add(stand);
        }
        if(input.m_bCrouch||input.m_bStand) {
            auto preserve=input;preserve.m_bCrouch=preserve.m_bStand=false;add(preserve);
        }
    }
    const auto base=out;int written=0;
    for(int i=0;i<(std::min)(2,count);++i)out[written++]=base[i];
    for(int i=0;i<size&&written<int(N);++i)out[written++]=extra[i];
    for(int i=2;i<count&&written<int(N);++i)out[written++]=base[i];
    return written;
}
}
auto CTextureBug::InputKey(const Input_t &input) -> CandidateKey
{
    return {float_key(input.m_flYaw),float_key(input.m_flKey),unsigned(input.m_bOriginal),
        float_key(input.m_flPhaseWhen),float_key(input.m_flPhaseYaw),unsigned(input.m_bCrouch),unsigned(input.m_bStand)};
}

auto CTextureBug::SetStance(MoveWrite_t& move,const Input_t& input) -> void
{
    if(input.m_bCrouch||input.m_bStand)move.m_nOwnedKeys|=IN_DUCK;
    if(input.m_bCrouch)move.m_nHeldKeys|=IN_DUCK;
}

auto CTextureBug::SameHull(const SolaceMove::Hull_t& a,const SolaceMove::Hull_t& b) -> bool
{
    return a.m_vecMins.m_x==b.m_vecMins.m_x&&a.m_vecMins.m_y==b.m_vecMins.m_y&&a.m_vecMins.m_z==b.m_vecMins.m_z&&
        a.m_vecMaxs.m_x==b.m_vecMaxs.m_x&&a.m_vecMaxs.m_y==b.m_vecMaxs.m_y&&a.m_vecMaxs.m_z==b.m_vecMaxs.m_z;
}

namespace {
// Small native contact/encoding losses are allowed; a useful moving ride must
// retain at least 98% of its root tangent speed per tick, losing at most 2 u/s a
// tick. Normal velocity is deliberately not constrained.
// botox 12-05 eve: was 2 u/s over the whole horizon = every 3+ tick hold proof failed on a wall that costs ~1 u/s a tick, the
// ride ended ("no sustainable holding input", travel rejects) while the published first tick lost the same speed anyway
double travel_minimum(double speed,int tick) {return speed-(std::min)(2.,speed*.02)*double(tick+1);}
}
// The travel checks below: Mori asks them only in its wallsurf solver (stance search), so plain texturebug published braking
// rides (user 12-05 "tb loses speed"; interium Texture Bug "not taken where it would cost speed"). Now always, except AirStuck
// (brakes on purpose) and reverse & brake.
auto CTextureBug::LumiaTravelStep(const Context_t& ctx,const Vector3& before,const Trial_t& state,int tick) const -> bool
{
    if(ctx.m_bStationary||ctx.m_bReverseBrake)return true;
    const double root=double(ctx.m_vecVelocity.m_x)*ctx.m_flTangent[0]+double(ctx.m_vecVelocity.m_y)*ctx.m_flTangent[1];
    if(!std::isfinite(root)||!state.m_bValid)return false;
    if(std::fabs(root)<=.1)return true; // no existing useful tangent travel to preserve
    const double sign=root<0?-1.:1.,minimum=travel_minimum(std::fabs(root),(std::max)(0,tick));
    const auto& coders=decision().coders;
    const double speed=sign*(double(shared::physics::Quantize(&coders[0],state.m_vecVelocity.m_x))*ctx.m_flTangent[0]+
        double(shared::physics::Quantize(&coders[1],state.m_vecVelocity.m_y))*ctx.m_flTangent[1]);
    const auto& p=state.m_vecOrigin;
    const double progress=sign*((double(p.m_x)-before.m_x)*ctx.m_flTangent[0]+(double(p.m_y)-before.m_y)*ctx.m_flTangent[1]);
    const auto noise=[](float a,float b){return 4.*(std::fabs(double(std::nextafter(a,INFINITY))-a)+std::fabs(double(std::nextafter(b,INFINITY))-b));};
    const double positionNoise=(std::max)(.000001,noise(before.m_x,p.m_x)*std::fabs(ctx.m_flTangent[0])+noise(before.m_y,p.m_y)*std::fabs(ctx.m_flTangent[1]));
    return std::isfinite(speed)&&speed>=minimum&&std::isfinite(progress)&&progress+positionNoise>=minimum/64.;
}
auto CTextureBug::LumiaTravelSafe(const Context_t& ctx,const LumiaPath_t& path) const -> bool
{
    if(ctx.m_bStationary||ctx.m_bReverseBrake)return true;
    for(int i=0;i<path.count;++i)if(!LumiaTravelStep(ctx,i?path.states[i-1].m_vecOrigin:ctx.m_vecOrigin,path.states[i],i))return false;
    return path.count>0;
}
auto CTextureBug::LumiaTravelReplacement(const Context_t& ctx,const LumiaPath_t& candidate,const LumiaPath_t& selected) const -> bool
{
    if(ctx.m_bStationary||ctx.m_bReverseBrake)return true;
    if(!LumiaTravelSafe(ctx,candidate))return false;
    // Gap stabilization cannot buy a slower ride after another route has
    // already proved faster useful tangent travel. One encoder quantum is noise.
    const double root=double(ctx.m_vecVelocity.m_x)*ctx.m_flTangent[0]+double(ctx.m_vecVelocity.m_y)*ctx.m_flTangent[1];
    if(std::fabs(root)<=.1)return true;
    const double sign=root<0?-1.:1.;
    auto speeds=[&](const LumiaPath_t& path) {
        std::array<double,2> result{INFINITY,0};
        for(int i=0;i<path.count;++i) {const auto& v=path.states[i].m_vecVelocity;
            result[1]=sign*(double(v.m_x)*ctx.m_flTangent[0]+double(v.m_y)*ctx.m_flTangent[1]);result[0]=(std::min)(result[0],result[1]);}
        return result;
    };
    const auto a=speeds(candidate),b=speeds(selected);
    const auto quantum=[](const auto& coder){return coder.valid&&!(coder.flags&1)?std::fabs(double(coder.high-coder.low)*coder.inv):0.;};
    const double noise=(std::max)(.0001,quantum(decision().coders[0])*std::fabs(ctx.m_flTangent[0])+quantum(decision().coders[1])*std::fabs(ctx.m_flTangent[1]));
    return a[0]+noise>=b[0]&&a[1]+noise>=b[1];
}
auto CTextureBug::LumiaRecordTravel(const Context_t& ctx,const LumiaPath_t& path) -> void
{
    auto& t=decision().travel;t.enabled=ctx.m_bStanceSearch;t.reverse_brake=ctx.m_bReverseBrake;
    t.root_valid=true;t.origin={ctx.m_vecOrigin.m_x,ctx.m_vecOrigin.m_y,ctx.m_vecOrigin.m_z};
    t.velocity={ctx.m_vecVelocity.m_x,ctx.m_vecVelocity.m_y,ctx.m_vecVelocity.m_z};
    t.normal={ctx.m_flNormal[0],ctx.m_flNormal[1]};t.tangent={ctx.m_flTangent[0],ctx.m_flTangent[1]};
    t.contact=decision().contact;t.reference_yaw=ctx.m_flReferenceYaw;t.camera_yaw=ctx.m_flCameraYaw;
    t.raw_forward=ctx.m_Base.m_flForward.value_or(0);t.raw_left=ctx.m_Base.m_flLeft.value_or(0);t.raw_buttons=ctx.m_Base.m_nButtons[0];
    t.opening_forward=ctx.m_flOpeningForward;t.opening_left=ctx.m_flOpeningLeft;
    const double root=double(ctx.m_vecVelocity.m_x)*ctx.m_flTangent[0]+double(ctx.m_vecVelocity.m_y)*ctx.m_flTangent[1];
    t.start_speed=std::fabs(root);t.minimum_speed=travel_minimum(t.start_speed,0);t.branch=path.branch;t.score=path.score;
    t.coverage_ticks=0;t.forecast_contact=false;t.braking=false;t.first_progress=t.total_progress=0;
    if(!path.count)return;
    const double sign=root<0?-1.:1.;
    for(int i=0;i<path.count;++i) {
        const auto& input=path.inputs[i];const double angle=input.m_flYaw*.0174532925199433;
        if(!input.m_bOriginal) {
            t.braking|=sign*input.m_flKey*(-std::sin(angle)*ctx.m_flTangent[0]+std::cos(angle)*ctx.m_flTangent[1])<-.001;
            if(input.m_flPhaseWhen>0&&input.m_flPhaseWhen<1) {
                const double phase=input.m_flPhaseYaw*.0174532925199433;
                t.braking|=sign*input.m_flKey*(-std::sin(phase)*ctx.m_flTangent[0]+std::cos(phase)*ctx.m_flTangent[1])<-.001;
            }
        }
        const auto& v=path.vertical[i];if(i==t.coverage_ticks&&(v.face||v.upper||v.rise_supported))++t.coverage_ticks;
    }
    t.forecast_contact=t.coverage_ticks>0;
    const auto progress=[&](const Vector3& p){return sign*((double(p.m_x)-ctx.m_vecOrigin.m_x)*ctx.m_flTangent[0]+(double(p.m_y)-ctx.m_vecOrigin.m_y)*ctx.m_flTangent[1]);};
    t.first_progress=progress(path.states[0].m_vecOrigin);t.total_progress=progress(path.states[path.count-1].m_vecOrigin);
}

auto CTextureBug::SetPhases(MoveWrite_t &move,const Input_t &input) -> void
{
    if(input.m_bCrouch){move.m_nOwnedKeys|=IN_DUCK;move.m_nHeldKeys|=IN_DUCK;}
    if(input.m_flPhaseWhen>0.f&&input.m_flPhaseWhen<1.f) {
        move.m_bIdleCamera=false;
        move.m_Strafe.Add(0.f,input.m_flYaw);
        move.m_Strafe.Add(input.m_flPhaseWhen,input.m_flPhaseYaw);
    }
}

auto CTextureBug::LumiaSameHull(const SolaceMove::Hull_t& a,const SolaceMove::Hull_t& b) -> bool
{
    return a.m_vecMins.m_x==b.m_vecMins.m_x&&a.m_vecMins.m_y==b.m_vecMins.m_y&&a.m_vecMins.m_z==b.m_vecMins.m_z&&
        a.m_vecMaxs.m_x==b.m_vecMaxs.m_x&&a.m_vecMaxs.m_y==b.m_vecMaxs.m_y&&a.m_vecMaxs.m_z==b.m_vecMaxs.m_z;
}

auto CTextureBug::LumiaCrouchPreview(Context_t& ctx,Trial_t& preview) -> bool
{
    if(!ctx.m_bAutoCrouch||!TimeLeft(ctx))return false;
    auto& crouch=decision().crouch;
    crouch.preview=true;
    ++ctx.m_nSims;++decision().evaluated;
    bool measured=false;
    Input_t input;input.m_flYaw=ctx.m_flCameraYaw;input.m_bCrouch=true;
    const bool ok=GetCL_Prediction()->Simulate(ctx.m_pController,ctx.m_pPawn,ctx.m_pCmd,1,[&](int) {
        WriteInput(ctx,input);return host().operation_failed;
    },[&](int) {
        preview.m_vecOrigin=PawnOrigin(ctx.m_pPawn);preview.m_vecVelocity=PawnVelocity(ctx.m_pPawn);
        preview.m_flDuck=host().predicted.duck;preview.m_bOnGround=(PawnFlags(ctx.m_pPawn)&FL_ONGROUND)!=0;
        const auto& p=preview.m_vecOrigin;const auto& v=preview.m_vecVelocity;
        measured=CurrentHull(ctx.m_pPawn,preview.m_Hull)&&host().predicted.actual_move_type==host().root.actual_move_type&&
            std::isfinite(p.m_x)&&std::isfinite(p.m_y)&&std::isfinite(p.m_z)&&std::isfinite(v.m_x)&&std::isfinite(v.m_y)&&std::isfinite(v.m_z);
        return true;
    },true);
    crouch.preview_valid=ok&&measured;
    preview.m_bValid=preview.m_bHullMeasured=crouch.preview_valid;
    if(crouch.preview_valid)crouch.preview_height=preview.m_Hull.m_vecMaxs.m_z-preview.m_Hull.m_vecMins.m_z;
    return crouch.preview_valid&&!LumiaSameHull(ctx.m_Hull,preview.m_Hull);
}

auto CTextureBug::LumiaWitness() -> bool
{
    if(!m_LumiaRoute.count)return true; // Measured approach, not a held route.
    const auto &expected=m_LumiaRoute.states[0];const auto &observed=host().predicted;
    SolaceMove::Hull_t publishedHull;
    const bool measuredPosture=!expected.m_bHullMeasured||(CurrentHull(static_cast<C_CSPlayerPawn*>(host().pawn),publishedHull)&&
        LumiaSameHull(expected.m_Hull,publishedHull)&&expected.m_flDuck==observed.duck);
    const bool posture=measuredPosture&&(!expected.m_AirResponse.valid||(CurrentHull(static_cast<C_CSPlayerPawn*>(host().pawn),publishedHull)&&
        expected.m_flHullHeight==publishedHull.m_vecMaxs.m_z&&expected.m_flDuck==observed.duck));
    const bool stance=!m_bStanceSearch||(expected.m_bHullValid&&CurrentHull(static_cast<C_CSPlayerPawn*>(host().pawn),publishedHull)&&
        SameHull(expected.m_Hull,publishedHull)&&expected.m_flDuck==observed.duck);
    if(posture&&stance&&expected.m_vecOrigin.m_x==observed.origin[0]&&expected.m_vecOrigin.m_y==observed.origin[1]&&expected.m_vecOrigin.m_z==observed.origin[2]&&
       expected.m_vecVelocity.m_x==observed.velocity[0]&&expected.m_vecVelocity.m_y==observed.velocity[1]&&expected.m_vecVelocity.m_z==observed.velocity[2]&&
       expected.m_bOnGround==bool(observed.flags&FL_ONGROUND)&&
       (!expected.m_AirResponse.valid||expected.m_flDuck==observed.duck))return true;
    host().operation_failed=true;host().sample.reason="Lumia published input differs from its validated path";
    ++decision().rejects[7];decision().rejected="Lumia publication witness mismatch";
    return false;
}

// Geometry supplies proposals only. Magnitude, normal pressure and interval
// timing remain distinct exact inputs until the native engine evaluates them.
auto CTextureBug::LumiaCandidates(const Context_t &ctx,const Input_t &seed,std::array<Input_t,40> &out,bool include_stances) const -> int
{
    int count=0;
    auto add=[&](Input_t input) {
        if(ctx.m_bStanceSearch&&!input.m_bOriginal){input.m_bCrouch=seed.m_bCrouch;input.m_bStand=seed.m_bStand;}
        if(!std::isfinite(input.m_flYaw)||!std::isfinite(input.m_flKey))return;
        const auto key=InputKey(input);
        for(int i=0;i<count;++i)if(InputKey(out[i])==key)return;
        if(count<int(out.size()))out[count++]=input;
    };
    const double target=std::clamp(m_HoldGap.value_or(ctx.m_flGap),.0001,.0625);
    auto feedback=ApproachInput(ctx,(ctx.m_flGap-target)*64.-ctx.m_flInto);
    if(ctx.m_bStanceSearch){feedback.m_bCrouch=seed.m_bCrouch;feedback.m_bStand=seed.m_bStand;}
    const float inward=SolaceMove::NormalizeYaw(std::atan2(-ctx.m_flNormal[1],-ctx.m_flNormal[0])*57.29577951308232f-90.f);
    auto pressure=[&](float amount) {
        Input_t input;input.m_flYaw=inward;input.m_flKey=amount;
        if(ctx.m_bStanceSearch){input.m_bCrouch=seed.m_bCrouch;input.m_bStand=seed.m_bStand;}return input;
    };
    auto timed=[&](float when,bool reverse) {
        if(!GetCL_MoveVars()->SubtickViewAngles())return;
        Input_t input=reverse?pressure(1.f):feedback;
        // Both intervals use the same side key, so the second yaw must use
        // that key's basis too (feedback may choose the right key).
        input.m_flKey=reverse?1.f:feedback.m_flKey;
        input.m_flPhaseWhen=when;
        input.m_flPhaseYaw=reverse?
            SolaceMove::NormalizeYaw(feedback.m_flYaw+(feedback.m_flKey<0?180.f:0.f)):
            SolaceMove::NormalizeYaw(inward+(feedback.m_flKey<0?180.f:0.f));
        add(input);
    };
    // Solace checks the untouched command and the measured seed's fine yaw
    // neighborhood. Keep those ahead of generic pressure/target proposals.
    Input_t original;original.m_bOriginal=true;add(original);add(seed);
    if(!seed.m_bOriginal)for(float offset:{-.005f,.005f,-.05f,.05f,-.5f,.5f}) {
        auto input=seed;input.m_flYaw=SolaceMove::NormalizeYaw(seed.m_flYaw+offset);add(input);
    }
    add(feedback);
    add(pressure(0.f));
    timed(.5f,false);
    add(pressure(.03f));
    add(pressure(-.03f));
    add(seed);
    timed(.5f,true);
    add(ApproachInput(ctx,(ctx.m_flGap-.02734375)*64.-ctx.m_flInto));
    // Fine normal-space corrections have a useful interpretation even when
    // a fixed yaw increment maps to very different pressure at another speed.
    const double spacing=(std::max)(ctx.m_flSpacing,.0000152587890625);
    for(double cells:{-1.,1.,-4.,4.,-16.,16.,-64.,64.}) {
        const double gap=std::clamp(target+cells*spacing,.0001,.0625);
        add(ApproachInput(ctx,(ctx.m_flGap-gap)*64.-ctx.m_flInto));
    }
    for(float when:{.125f,.875f}){timed(when,false);timed(when,true);}
    for(float magnitude:{.003f,-.003f,.3f,-.3f,1.f,-1.f})add(pressure(magnitude));
    for(float offset:{-.005f,.005f,-.05f,.05f,-.5f,.5f}) {
        auto input=feedback;input.m_flYaw=SolaceMove::NormalizeYaw(input.m_flYaw+offset);add(input);
    }
    if(ctx.m_bAutoCrouch) {
        const auto standing=out;const int size=count;count=0;
        for(int i=0;i<size&&count<int(out.size());++i) {
            add(standing[i]);
            if(!standing[i].m_bOriginal){auto crouched=standing[i];crouched.m_bCrouch=true;add(crouched);}
        }
    }

    return include_stances?mix_stances(ctx,seed,feedback,out,count,[](const auto& input){return InputKey(input);}):count;
}

auto CTextureBug::LumiaHoldCandidates(const Context_t& ctx,const Input_t& last,std::array<Input_t,20>& out) const -> int
{
    int count=0;
    auto add=[&](Input_t input) {
        if(ctx.m_bAutoCrouch&&last.m_bCrouch) {
            if(input.m_bOriginal)return;
            input.m_bCrouch=true;
        }
        if(ctx.m_bStanceSearch&&!input.m_bOriginal){input.m_bCrouch=last.m_bCrouch;input.m_bStand=last.m_bStand;}
        if(!std::isfinite(input.m_flYaw)||!std::isfinite(input.m_flKey)||
           !std::isfinite(input.m_flPhaseWhen)||!std::isfinite(input.m_flPhaseYaw))return;
        for(int i=0;i<count;++i)if(InputKey(input)==InputKey(out[i]))return;
        if(count<16)out[count++]=input;
    };
    const double target=std::clamp(m_HoldGap.value_or(ctx.m_flGap),.0001,.0625);
    auto feedback=ApproachInput(ctx,(ctx.m_flGap-target)*64.-ctx.m_flInto);
    if(ctx.m_bStanceSearch){feedback.m_bCrouch=last.m_bCrouch;feedback.m_bStand=last.m_bStand;}
    add(last);add(feedback);
    const double spacing=(std::max)(ctx.m_flSpacing,.0000152587890625);
    for(double sign:{-1.,1.}) {
        const double gap=std::clamp(target+sign*spacing,.0001,.0625);
        add(ApproachInput(ctx,(ctx.m_flGap-gap)*64.-ctx.m_flInto));
    }
    if(GetCL_MoveVars()->SubtickViewAngles()) {
        const float inward=SolaceMove::NormalizeYaw(std::atan2(-ctx.m_flNormal[1],-ctx.m_flNormal[0])*57.29577951308232f-90.f);
        for(float when:{.5f,.125f,.875f}) {
            auto timed=feedback;timed.m_flPhaseWhen=when;
            timed.m_flPhaseYaw=SolaceMove::NormalizeYaw(inward+(feedback.m_flKey<0?180.f:0.f));
            add(timed);
        }
    }
    auto neutral=feedback;neutral.m_flKey=0;add(neutral);
    Input_t original;original.m_bOriginal=true;add(original);
    const auto neighborhood=last.m_bOriginal?feedback:last;
    for(float offset:{-.005f,.005f,-.05f,.05f,-.5f,.5f}) {
        auto input=neighborhood;input.m_flYaw=SolaceMove::NormalizeYaw(input.m_flYaw+offset);add(input);
    }
    if(count<16) {
        std::array<Input_t,40> extra{};const int size=LumiaCandidates(ctx,last,extra,false);
        for(int i=0;i<size&&count<16;++i)add(extra[i]);
    }
    if(ctx.m_bAutoCrouch&&!last.m_bCrouch) {
        const auto current=out;const int size=count;count=0;
        for(int i=0;i<size&&count<int(out.size());++i) {
            add(current[i]);
            if(!current[i].m_bOriginal){auto crouched=current[i];crouched.m_bCrouch=true;add(crouched);}
        }
    }

    return mix_stances(ctx,last,feedback,out,count,[](const auto& input){return InputKey(input);});
}

auto CTextureBug::LumiaFutureOriginal(Context_t& writer,const Context_t& root) -> bool
{
    if(!std::isfinite(writer.m_flOpeningForward)||!std::isfinite(writer.m_flOpeningLeft)||
       !std::isfinite(root.m_flOpeningForward)||!std::isfinite(root.m_flOpeningLeft))return false;
    if(writer.m_flOpeningForward==root.m_flOpeningForward&&writer.m_flOpeningLeft==root.m_flOpeningLeft)return true;
    auto& steps=writer.m_Base.m_Steps;
    auto opening=std::find_if(steps.begin(),steps.end(),[](const auto& step){return step.GetButton()==0&&step.GetWhen()==0;});
    if(opening==steps.end()) {
        if(steps.size()>=256)return false;
        opening=steps.insert(steps.begin(),SubtickStepData_t{});
        opening->m_nButton=0;opening->m_bPressed=false;opening->m_flWhen=0;
    }
    auto rebase=[](float from,float prior,std::optional<float>& delta) {
        const float target=prior+delta.value_or(0);float adjusted=target-from;
        const float neighbor=std::nextafter(adjusted,target>from+adjusted?INFINITY:-INFINITY);
        if(std::fabs(double(from+neighbor)-target)<std::fabs(double(from+adjusted)-target))adjusted=neighbor;
        if(!std::isfinite(target)||!std::isfinite(adjusted))return false;
        delta=adjusted;return true;
    };
    return rebase(writer.m_flOpeningForward,root.m_flOpeningForward,opening->m_flForwardDelta)&&
        rebase(writer.m_flOpeningLeft,root.m_flOpeningLeft,opening->m_flLeftDelta);
}

// Reuse the older air-stuck search's pressure scale, with a small separate
// braking family. These are proposals only; full native replay proves support.
auto CTextureBug::LumiaHoldCandidates(const Context_t& ctx,const Input_t& last,std::array<Input_t,16>& out) const -> int
{
    std::array<Input_t,20> candidates{};const int count=LumiaHoldCandidates(ctx,last,candidates);
    const int size=(std::min)(count,int(out.size()));std::copy_n(candidates.begin(),size,out.begin());return size;
}

auto CTextureBug::LumiaRecoveryCandidates(const Context_t& ctx,std::array<Input_t,16>& out) const -> int
{
    int count=0;
    auto add=[&](float push,float brake) {
        const double x=-ctx.m_flNormal[0]*push-ctx.m_flTangent[0]*brake;
        const double y=-ctx.m_flNormal[1]*push-ctx.m_flTangent[1]*brake;
        const double length=std::sqrt(x*x+y*y);
        if(!std::isfinite(length)||length<=0)return;
        const double direction=std::atan2(y,x)*57.29577951308232;
        const float left=SolaceMove::NormalizeYaw(float(direction-90));
        const float right=SolaceMove::NormalizeYaw(float(direction+90));
        const bool chooseLeft=std::cos((left-ctx.m_flReferenceYaw)*.0174532925199433)>=std::cos((right-ctx.m_flReferenceYaw)*.0174532925199433);
        Input_t input;input.m_flYaw=chooseLeft?left:right;input.m_flKey=float((std::min)(length,1.))*(chooseLeft?1.f:-1.f);
        input.m_bCrouch=ctx.m_bAutoCrouch&&m_Input.m_bCrouch;
        for(int i=0;i<count;++i)if(InputKey(out[i])==InputKey(input))return;
        if(count<int(out.size()))out[count++]=input;
    };
    const float brake=ctx.m_flAccel>0?(std::min)(std::fabs(ctx.m_flAlongSigned)/(2.f*ctx.m_flAccel),1.f):0.f;
    // Interleave braking while leaving room for every pure pressure scale.
    for(float push:{1.f,.3f,.1f,.03f,.01f,.003f,.001f,.0003f,.0001f,.00003f,.00001f,.000003f}) {
        add(push,0);
        if((!ctx.m_bStanceSearch||ctx.m_bReverseBrake)&&brake>0&&(push==.3f||push==.1f||push==.03f||push==.01f))add(push,brake);
    }
    return count;
}

auto CTextureBug::LumiaLimit(const Context_t& ctx,unsigned causes,int required) -> void
{
    auto& d=decision();auto& sample=ctx.m_bLumiaSeed?d.seed_limit:d.search_limit;
    sample.causes|=causes;
    if(sample.first)return;
    sample.first=causes;sample.milliseconds=ctx.m_Timer.Ms();
    const double allowance=std::clamp(double(Settings::Misc::LumiaTextureBugSearchMs),.5,50.);
    sample.allowance=ctx.m_bLumiaSeed?allowance*.5:allowance;
    sample.trials=ctx.m_nSims;sample.steps=host().sample.steps;
    sample.traces_left=SolaceMove::TracesLeft();sample.required=required;sample.phase=d.phase;
}

auto CTextureBug::LumiaUpperWall(const Context_t& ctx,const Vector3& p,const float dir[2],float reach) -> Wall_t
{
    ++decision().upper_queries;
    auto wall=ProbeWall(ctx,p,dir,ctx.m_Hull.m_vecMaxs.m_z-.125f,reach);
    decision().upper_acquired|=wall.m_bFound;
    return wall;
}

// botox 12-05: interium Leg Surf = a wall line at the bottom of the bbox; mid / upper probes never see a face only at the feet
auto CTextureBug::LumiaLowerWall(const Context_t& ctx,const Vector3& p,const float dir[2],float reach) -> Wall_t
{
    ++decision().lower_queries;
    auto wall=ProbeWall(ctx,p,dir,ctx.m_Hull.m_vecMins.m_z+.125f,reach);
    decision().lower_acquired|=wall.m_bFound;
    return wall;
}

// A thin upper band must touch a vertical face while a band below is clear.
// This establishes upper-only contact, not a brush type or an exact bottom lip.
auto CTextureBug::LumiaUpperContact(const Context_t& ctx,const Vector3& p,const float normal[2],double estimate,VerticalContact& out,bool count) -> bool
{
    if(count)++decision().upper_queries;
    out.hull_top=p.m_z+ctx.m_Hull.m_vecMaxs.m_z;
    if(!std::isfinite(out.hull_top)||ctx.m_Hull.m_vecMaxs.m_z-ctx.m_Hull.m_vecMins.m_z<2.f)return false;
    if(!SolaceMove::TakeTrace(2)){out.trace_limited=true;decision().truncated=true;LumiaLimit(ctx,limit_traces,2);return false;}
    const float length=float((std::max)(0.,estimate))+.875f;
    const Vector3 a{p.m_x+normal[0]*.125f,p.m_y+normal[1]*.125f,p.m_z};
    const Vector3 b{a.m_x-normal[0]*length,a.m_y-normal[1]*length,a.m_z};
    auto mins=ctx.m_Hull.m_vecMins,maxs=ctx.m_Hull.m_vecMaxs;
    mins.m_z=maxs.m_z-.25f;
    CGameTrace upper{},lower{};SolaceMove::Trace(a,b,mins,maxs,upper);
    out.start_solid=upper.bStartSolid;out.fraction=upper.flFraction;
    out.normal={upper.vecNormal.m_x,upper.vecNormal.m_y,upper.vecNormal.m_z};
    if(host().operation_failed||host().fault||!SolaceMove::IsHit(upper)||upper.flFraction<=0||
       std::fabs(upper.vecNormal.m_z)>.2f||upper.vecNormal.m_x*normal[0]+upper.vecNormal.m_y*normal[1]<.9f)return false;
    out.upper=true;
    out.plane=normal[0]*(double(a.m_x)+(double(b.m_x)-a.m_x)*upper.flFraction)+
        normal[1]*(double(a.m_y)+(double(b.m_y)-a.m_y)*upper.flFraction)-.03125;
    mins.m_z=ctx.m_Hull.m_vecMaxs.m_z-2.f;maxs.m_z=mins.m_z+.25f;
    SolaceMove::Trace(a,b,mins,maxs,lower);
    out.start_solid|=lower.bStartSolid;
    // A blocked, invalid or unavailable lower trace is not evidence of a lip.
    out.lower=lower.bStartSolid||lower.flFraction!=1.f;
    if(host().operation_failed||host().fault||out.lower)return false;
    if(count)++decision().upper_contacts;return true;
}

auto CTextureBug::LumiaGeometry(const Context_t& ctx,const Vector3& p,GeometryCheck& out) -> void
{
    out={};out.checked=true;out.origin={p.m_x,p.m_y,p.m_z};
    Trial_t state;state.m_vecOrigin=p;out.gap=EndGap(ctx,state);out.plane=ctx.m_flPlane;
    out.face=HullPlane(ctx,p,ctx.m_flNormal,out.gap,out.plane)&&std::fabs(out.plane-ctx.m_flPlane)<=.125;
    if(!host().operation_failed&&!host().fault)
        out.band_clear=LumiaUpperContact(ctx,p,ctx.m_flNormal,out.gap,out.band,false)&&std::fabs(out.band.plane-ctx.m_flPlane)<=.125;
}

// Replay a whole candidate prefix from the authoritative command start. The
// engine has no nested speculative transactions; extending a prefix therefore
// replays its inputs rather than writing a hypothetical pawn state into memory.
auto CTextureBug::LumiaTrial(Context_t &ctx,LumiaPath_t &path,int suffix_mode,float brake_push,float brake_strength) -> bool
{
    path.failure={};path.failure.horizon=path.count;
    if(path.count<1||path.count>LUMIA_HORIZON)return false;
    if(!TimeLeft(ctx)){path.failure.valid=true;path.failure.code=host().operation_failed||host().fault?7:6;path.failure.reason=decision().rejected;return false;}
    if(host().sample.steps+path.count>LUMIA_STEP_CAP){decision().truncated=true;++decision().rejects[6];decision().rejected="Lumia native-step reserve exhausted";
        LumiaLimit(ctx,limit_steps,path.count);
        path.failure.valid=true;path.failure.code=6;path.failure.reason=decision().rejected;return false;}
    ++ctx.m_nSims;++decision().evaluated;
    if(ctx.m_bStanceSearch)++decision().stance.trials[path.inputs[0].m_bCrouch?1:path.inputs[0].m_bStand?2:0];
    const auto prior=path.states;
    const int existing=path.count-1;
    path.catch_tick=-1;path.score={};
    float low{},high{};bool rejected=false;int completed=0,evaluating=-1;
    auto reject=[&](unsigned slot,const char *reason) {
        auto& f=path.failure;f.valid=true;f.tick=evaluating;f.code=int(slot);f.reason=reason;
        f.root={ctx.m_vecOrigin.m_x,ctx.m_vecOrigin.m_y,ctx.m_vecOrigin.m_z};
        if(evaluating>=0&&evaluating<path.count) {
            const auto& s=path.states[evaluating];f.origin={s.m_vecOrigin.m_x,s.m_vecOrigin.m_y,s.m_vecOrigin.m_z};
            f.velocity={s.m_vecVelocity.m_x,s.m_vecVelocity.m_y,s.m_vecVelocity.m_z};
            f.input=InputKey(path.inputs[evaluating]);
            f.vertical=path.vertical[evaluating];
        }
        ++decision().rejects[slot];decision().rejected=reason;rejected=true;return true;
    };
    const bool ok=GetCL_Prediction()->Simulate(ctx.m_pController,ctx.m_pPawn,ctx.m_pCmd,path.count,[&](int tick) {
        Context_t writer=ctx;
        if(tick&&!CL_Prediction::ReadCmdMove(ctx.m_pPawn,writer.m_flOpeningForward,writer.m_flOpeningLeft)) {
            host().operation_failed=true;host().sample.reason="Lumia future opening input unavailable";return true;
        }
        if(tick&&suffix_mode) {
            const auto& state=path.states[tick-1];writer.m_vecOrigin=state.m_vecOrigin;writer.m_vecVelocity=state.m_vecVelocity;
            if((ctx.m_bStationary||ctx.m_bStanceSearch)&&ctx.m_AirResponse.valid) {
                writer.m_AirResponse=state.m_AirResponse;
                writer.m_flAccel=state.m_AirResponse.acceleration*.5f;
                writer.m_flWishCap=state.m_AirResponse.wishcap;
            }
            writer.m_flGap=EndGap(ctx,state);
            if(state.m_bHullMeasured)writer.m_Hull=state.m_Hull;
            else if(ctx.m_bStationary)writer.m_Hull.m_vecMaxs.m_z=state.m_flHullHeight;
            writer.m_flInto=-(state.m_vecVelocity.m_x*ctx.m_flNormal[0]+state.m_vecVelocity.m_y*ctx.m_flNormal[1]);
            writer.m_flAlongSigned=state.m_vecVelocity.m_y*ctx.m_flNormal[0]-state.m_vecVelocity.m_x*ctx.m_flNormal[1];
            writer.m_flReferenceYaw=path.inputs[tick-1].m_bOriginal?ctx.m_flCameraYaw:path.inputs[tick-1].m_flYaw;
            const double target=std::clamp(m_HoldGap.value_or(ctx.m_flGap),.0001,.0625);
            path.inputs[tick]=suffix_mode>=2?LumiaBrakeInput(writer,brake_push,brake_strength):
                ApproachInput(writer,(writer.m_flGap-target)*64.-writer.m_flInto);
            if(ctx.m_bAutoCrouch||ctx.m_bStanceSearch||ctx.m_bStationary) {
                path.inputs[tick].m_bCrouch=path.inputs[tick-1].m_bCrouch;
                path.inputs[tick].m_bStand=path.inputs[tick-1].m_bStand;
            }
        }
        if(path.inputs[tick].m_bCrouch&&path.inputs[tick].m_bStand) {
            host().operation_failed=true;host().sample.reason="Contradictory native stance input";return true;
        }
        if(tick&&path.inputs[tick].m_bOriginal&&!LumiaFutureOriginal(writer,ctx))return true;
        WriteInput(writer,path.inputs[tick]);
        if(!tick) {
            if(path.inputs[tick].m_bCrouch)++decision().crouch.crouch_trials;
            else ++decision().crouch.standing_trials;
        }
        return host().operation_failed;
    },[&](int tick) {
        evaluating=tick;
        auto &state=path.states[tick];state.m_vecOrigin=PawnOrigin(ctx.m_pPawn);state.m_vecVelocity=PawnVelocity(ctx.m_pPawn);
        path.vertical[tick]={};
        const auto &p=state.m_vecOrigin;const auto &v=state.m_vecVelocity;
        state.m_bValid=std::isfinite(p.m_x)&&std::isfinite(p.m_y)&&std::isfinite(p.m_z)&&
            std::isfinite(v.m_x)&&std::isfinite(v.m_y)&&std::isfinite(v.m_z);
        state.m_bOnGround=(PawnFlags(ctx.m_pPawn)&FL_ONGROUND)!=0;
        state.m_flDuck=host().predicted.duck;
        if(!state.m_bValid)return reject(0,"Lumia native state is nonfinite");
        if(ctx.m_bRiseAssisted) {
            const auto jump=JumpTick();
            if(!jump||*jump!=ctx.m_RiseProposal.jump_tick)return reject(1,"AirStuck rise trajectory changes jump history");
            if(host().predicted.duck!=host().root.duck)return reject(1,"AirStuck rise trajectory changes posture");
            if(!tick&&suffix_mode!=2) {
                for(int axis=0;axis<3;++axis)
                    if((&p.m_x)[axis]!=ctx.m_RiseProposal.origin[axis]||(&v.m_x)[axis]!=ctx.m_RiseProposal.velocity[axis])
                        return reject(7,"AirStuck rise input differs from source proposal");
            }
        }
        if((ctx.m_bStationary||ctx.m_bStanceSearch)&&ctx.m_AirResponse.valid) {
            state.m_AirResponse=ReadAirResponse(host().predicted);
            if(!state.m_AirResponse.valid)return reject(0,"AirStuck future acceleration fields unavailable");
        }
        if(host().predicted.actual_move_type!=host().root.actual_move_type)return reject(1,"Lumia trajectory changes movement type");
        auto nativeHull=ctx.m_Hull;
        if((ctx.m_bStationary||ctx.m_bAutoCrouch||ctx.m_bStanceSearch)&&!CurrentHull(ctx.m_pPawn,nativeHull)) {
            if(ctx.m_bStanceSearch)++decision().stance.hull_unavailable;
            return reject(0,"Native future collision hull unavailable");
        }
        state.m_flHullHeight=nativeHull.m_vecMaxs.m_z;
        state.m_bHullMeasured=ctx.m_bAutoCrouch;state.m_Hull=nativeHull;
        state.m_bHullValid=ctx.m_bStanceSearch;
        if(tick<existing) {
            const auto &old=prior[tick];
            if(old.m_bValid&&(old.m_vecOrigin.m_x!=p.m_x||old.m_vecOrigin.m_y!=p.m_y||old.m_vecOrigin.m_z!=p.m_z||
                old.m_vecVelocity.m_x!=v.m_x||old.m_vecVelocity.m_y!=v.m_y||old.m_vecVelocity.m_z!=v.m_z||old.m_bOnGround!=state.m_bOnGround||
                ((ctx.m_bStationary||ctx.m_bStanceSearch)&&old.m_flDuck!=state.m_flDuck)||
                ((ctx.m_bStationary||ctx.m_bStanceSearch)&&ctx.m_AirResponse.valid&&old.m_AirResponse!=state.m_AirResponse)||
                ((ctx.m_bStationary||ctx.m_bStanceSearch)&&old.m_flHullHeight!=state.m_flHullHeight))) {
                host().operation_failed=true;host().sample.reason="Lumia prefix changed on native replay";
                return reject(7,"Lumia native prefix is not repeatable");
            }
            if(old.m_bValid&&((old.m_bHullMeasured&&(old.m_flDuck!=state.m_flDuck||!LumiaSameHull(old.m_Hull,nativeHull)))||
                (ctx.m_bStanceSearch&&(!old.m_bHullValid||!SameHull(old.m_Hull,nativeHull)||old.m_flDuck!=state.m_flDuck)))) {
                host().operation_failed=true;host().sample.reason="Native stance prefix changed on replay";
                return reject(7,"Native stance prefix is not repeatable");
            }
        }
        if(ctx.m_bStationary) {
            if(SolaceMove::TracesLeft()<1){LumiaLimit(ctx,limit_traces);return reject(6,"AirStuck ground trace unavailable");}
            auto groundContext=ctx;groundContext.m_Hull=nativeHull;const float unshifted[2]{};
            if(GroundBelow(groundContext,p,unshifted,.125f)){++decision().stationary.ground_rejections;return reject(1,"AirStuck trajectory has ordinary support under its footprint");}
        }
        if(state.m_bOnGround) {
            auto nativeContext=ctx;nativeContext.m_Hull=nativeHull;
            if(GroundBelow(nativeContext,p,ctx.m_flNormal,2.f))return reject(1,"Lumia trajectory reaches real ground");
        }
        const double gap=EndGap(ctx,state);
        path.failure.gap=gap;
        if(gap<-.03125||gap>.125)return reject(3,"Lumia trajectory leaves the contact band");
        auto& motion=path.vertical[tick];
        motion.measured=true;
        const auto& beforeP=tick?path.states[tick-1].m_vecOrigin:ctx.m_vecOrigin;
        const auto& beforeV=tick?path.states[tick-1].m_vecVelocity:ctx.m_vecVelocity;
        constexpr double dt=1./64.;
        motion.from_z=beforeP.m_z;motion.from_vz=beforeV.m_z;motion.z=p.m_z;motion.vz=v.m_z;
        motion.free_z=double(beforeP.m_z)+double(beforeV.m_z)*dt-.5*ctx.m_flGravity*dt*dt;
        motion.free_vz=float(double(beforeV.m_z)-ctx.m_flGravity*dt);
        motion.saved_z=double(p.m_z)-motion.free_z;motion.saved_vz=v.m_z-motion.free_vz;
        motion.hull_top=p.m_z+nativeHull.m_vecMaxs.m_z;motion.duck=host().predicted.duck;
        motion.posture_changed=host().predicted.duck!=host().root.duck;
        if(ctx.m_bAutoCrouch||ctx.m_bStanceSearch) {
            const auto& priorHull=tick?path.states[tick-1].m_Hull:ctx.m_Hull;
            const float priorDuck=tick?path.states[tick-1].m_flDuck:host().root.duck;
            motion.posture_changed=state.m_flDuck!=priorDuck||!SameHull(nativeHull,priorHull);
            if(ctx.m_bStanceSearch&&motion.posture_changed)++decision().stance.transitions;
        }
        const double zNoise=(std::max)(.0001,4.*std::fabs(double(std::nextafter(beforeP.m_z,INFINITY))-beforeP.m_z));
        const float vNoise=(std::max)(float(ctx.m_flGravity*dt*.125),4.f*std::fabs(std::nextafter(motion.free_vz,INFINITY)-motion.free_vz));
        // Positive support against expected gravity, not a particular end vz.
        // Rising ceiling impacts and unimpeded jump apexes cannot qualify.
        motion.supported=std::isfinite(ctx.m_flGravity)&&ctx.m_flGravity>0&&std::isfinite(motion.saved_vz)&&
            beforeV.m_z<=0&&v.m_z<=0&&motion.saved_vz>vNoise&&motion.saved_z>=-zNoise;
        auto& geometry=decision().drop_geometry;
        if(!tick&&decision().holding&&!motion.supported&&!geometry.checked&&Settings::Debug::TextureBugLog&&SolaceMove::TracesLeft()>=12) {
            // Geometry only, once per command. A face is not a holding proof.
            geometry.checked=true;geometry.input=InputKey(path.inputs[0]);LumiaGeometry(ctx,ctx.m_vecOrigin,geometry.root);
            if(!host().operation_failed&&!host().fault)LumiaGeometry(ctx,p,geometry.forecast);
        }
        const bool stopped=std::fabs(v.m_z)<=ctx.m_flFallFloor;
        double plane=ctx.m_flPlane;
        auto nativeContext=ctx;nativeContext.m_Hull=nativeHull;
        motion.face=motion.supported&&stopped&&HullPlane(nativeContext,p,ctx.m_flNormal,gap,plane)&&std::fabs(plane-ctx.m_flPlane)<=.125;
        if(ctx.m_bRiseAssisted&&!motion.posture_changed&&LumiaSameHull(ctx.m_Hull,nativeHull)&&!state.m_bOnGround) {
            const double dz=double(p.m_z)-beforeP.m_z;
            const bool rising=(motion.saved_vz>=4.f&&v.m_z>0.f)||(dz>=.01&&motion.saved_z>=.06);
            const bool settled=std::fabs(dz)<=.001&&std::fabs(v.m_z)<=ctx.m_flFallFloor;
            motion.rise_supported=(rising||settled)&&HullPlane(nativeContext,p,ctx.m_flNormal,gap,plane)&&std::fabs(plane-ctx.m_flPlane)<=.125;
        }
        bool upper=false;
        if(!motion.face&&motion.supported&&(!motion.posture_changed||ctx.m_bStanceSearch)) {
            auto upperContext=ctx;upperContext.m_Hull=nativeHull;
            upper=LumiaUpperContact(upperContext,p,ctx.m_flNormal,gap,motion)&&std::fabs(motion.plane-ctx.m_flPlane)<=.125;
            if(upper)plane=motion.plane;
        }
        const bool contact=motion.face||upper||motion.rise_supported;
        path.failure.plane_error=plane-ctx.m_flPlane;
        if(path.catch_tick<0&&contact){path.catch_tick=tick;low=high=p.m_z;}
        if(path.catch_tick>=0) {
            if(!contact)return reject(motion.trace_limited?6:!motion.supported?5:3,"Lumia continuation lacks supported motion or wall contact");
            low=(std::min)(low,p.m_z);high=(std::max)(high,p.m_z);
            path.failure.height_span=high-low;
            if(!ctx.m_bRiseAssisted&&high-low>.25f)return reject(5,"Lumia held height varies by more than a quarter unit");
            path.score.quality=2;path.score.catch_tick=path.catch_tick;path.score.held_ticks=tick-path.catch_tick;
            if(path.score.held_ticks>=2)path.score.quality=3;
        }
        else path.score.quality=1;
        if(!LumiaTravelStep(ctx,beforeP,state,tick)) {++decision().travel.rejected;return reject(4,"Wallsurf tangent travel is not preserved");}
        if(!path.score.observe(v.m_x,v.m_y,ctx.m_flTangent[0],ctx.m_flTangent[1],decision().coders))return reject(0,"Lumia speed encoding failed");
        path.score.key=InputKey(path.inputs[0]);
        ++completed;return false;
    },true);
    const int observed=(std::min)(path.count,completed+(rejected&&evaluating>=0?1:0));
    if(path.catch_tick>=0)++decision().catch_trials;
    decision().best_partial_held=(std::max)(decision().best_partial_held,path.score.held_ticks);
    if(observed>decision().vertical_count) {
        decision().vertical_count=observed;
        for(int i=0;i<observed;++i)decision().vertical_ticks[i]=path.vertical[i];
    }
    if(!ok||rejected||completed!=path.count) {
        if(host().operation_failed||host().fault)LumiaLimit(ctx,limit_fault,path.count);
        if(!path.failure.valid){evaluating=completed;reject(host().operation_failed||host().fault?7:0,"Lumia native prefix could not complete");}
        return false;
    }
    ++decision().compared;
    if(path.score.quality==3)++decision().continuations;
    return true;
}

auto CTextureBug::LumiaBrakeInput(const Context_t& ctx,float push,float strength) const -> Input_t
{
    const double acceleration=2.*ctx.m_flAccel;
    const double target=ctx.m_BrakeGap.value_or(m_HoldGap.value_or(ctx.m_flGap));
    const double into=-(ctx.m_vecVelocity.m_x*ctx.m_flNormal[0]+ctx.m_vecVelocity.m_y*ctx.m_flNormal[1]);
    const double along=ctx.m_vecVelocity.m_y*ctx.m_flNormal[0]-ctx.m_vecVelocity.m_x*ctx.m_flNormal[1];
    const double desiredInto=ctx.m_BrakeInto.value_or((ctx.m_flGap-target)*64.);
    const double normal=acceleration>0?std::clamp((desiredInto-into)/acceleration+push,-1.,1.):0.;
    const double remaining=std::sqrt((std::max)(0.,1.-normal*normal));
    const double tangent=acceleration>0?std::clamp(-along/acceleration,-remaining,remaining)*strength:0.;
    const double x=-ctx.m_flNormal[0]*normal-ctx.m_flNormal[1]*tangent;
    const double y=-ctx.m_flNormal[1]*normal+ctx.m_flNormal[0]*tangent;
    const double length=std::hypot(x,y);
    Input_t input;
    if(!std::isfinite(length)||length<=0){input.m_flYaw=ctx.m_flCameraYaw;return input;}
    const double yaw=std::atan2(y,x)*57.29577951308232;
    const float left=SolaceMove::NormalizeYaw(float(yaw-90.));
    const float right=SolaceMove::NormalizeYaw(float(yaw+90.));
    const bool useLeft=std::cos((left-ctx.m_flReferenceYaw)*.0174532925199433)>=std::cos((right-ctx.m_flReferenceYaw)*.0174532925199433);
    input.m_flYaw=useLeft?left:right;input.m_flKey=float((std::min)(length,1.))*(useLeft?1.f:-1.f);return input;
}

auto CTextureBug::LumiaBrake(Context_t& ctx,LumiaPath_t& selected) -> void
{
    auto& d=decision().stationary;
    const bool currentSeed=selected.count>=1&&selected.score.quality>=2&&selected.states[0].m_bValid&&
        (selected.vertical[0].supported||(ctx.m_bRiseAssisted&&selected.rise_assisted&&selected.vertical[0].rise_supported));
    if(!ctx.m_bStationary||selected.catch_tick!=0||!currentSeed)return;
    d.support_ready=selected.score.quality==3&&selected.count>=3;
    auto braking=ctx;braking.m_BrakeGap=m_HoldGap.value_or(ctx.m_flGap);
    const double target=*braking.m_BrakeGap;
    const double tolerance=(std::max)(.0001,4.*std::fabs(ctx.m_flSpacing));
    const double envelope=(std::max)(tolerance,std::fabs(ctx.m_flGap-target));
    auto gap_error=[&](const LumiaPath_t& path) {
        double worst=0;
        for(int i=0;i<path.count;++i)worst=(std::max)(worst,std::fabs(EndGap(ctx,path.states[i])-target));
        return worst;
    };
    d.response=ctx.m_AirResponse;d.gap_target=target;d.root_gap_error=ctx.m_flGap-target;
    auto speed=[](const Trial_t& state){return std::hypot(double(state.m_vecVelocity.m_x),double(state.m_vecVelocity.m_y));};
    auto travel=[&](const LumiaPath_t& path) {
        double distance=0;auto prior=ctx.m_vecOrigin;
        for(int i=0;i<path.count;++i) {
            const auto& point=path.states[i].m_vecOrigin;
            distance+=std::hypot(double(point.m_x)-prior.m_x,double(point.m_y)-prior.m_y);prior=point;
        }
        return distance;
    };
    auto stopped=[&](const LumiaPath_t& path) {
        if(path.count<3)return false;
        for(int i=0;i<path.count;++i)if(speed(path.states[i])>.1||
            std::fabs(path.states[i].m_vecOrigin.m_z-ctx.m_vecOrigin.m_z)>.001)return false;
        const auto& end=path.states[path.count-1].m_vecOrigin;
        return std::hypot(double(end.m_x)-ctx.m_vecOrigin.m_x,double(end.m_y)-ctx.m_vecOrigin.m_y)<=.01&&gap_error(path)<=envelope;
    };
    auto describe=[&] {
        d.support_ready=selected.count>=3&&selected.score.quality==3;
        for(int i=0;i<selected.count;++i)d.support_ready&=selected.vertical[i].supported;
        const auto& end=selected.states[selected.count-1];d.forecast_speed=speed(end);d.first_speed=speed(selected.states[0]);
        d.displacement=std::hypot(double(end.m_vecOrigin.m_x)-ctx.m_vecOrigin.m_x,double(end.m_vecOrigin.m_y)-ctx.m_vecOrigin.m_y);
        d.predicted_stopped=stopped(selected);
        d.forecast_gap_error=gap_error(selected);
        d.path_travel=travel(selected);
        d.first_into=-(selected.states[0].m_vecVelocity.m_x*ctx.m_flNormal[0]+selected.states[0].m_vecVelocity.m_y*ctx.m_flNormal[1]);
        d.first_target_into=braking.m_BrakeInto.value_or((ctx.m_flGap-target)*64.);
        d.first_delta_into=d.first_into+ctx.m_vecVelocity.m_x*ctx.m_flNormal[0]+ctx.m_vecVelocity.m_y*ctx.m_flNormal[1];
    };
    describe();
    if(d.predicted_stopped)return;
    d.braking=true;const auto fallback=selected;
    d.baseline_travel=travel(fallback);d.gap_envelope=envelope;
    const double baselineGap=gap_error(fallback);
    const double baselineTerminalGap=std::fabs(EndGap(ctx,fallback.states[fallback.count-1])-target);
    const double baselineFirstGap=std::fabs(EndGap(ctx,fallback.states[0])-target);
    const double gapCell=(std::max)(.00000001,std::fabs(ctx.m_flSpacing)*.5);
    const int ceiling=(std::min)(LUMIA_TRIAL_CAP,ctx.m_nSims+36);
    auto consider=[&](float push,float strength,int normalMode,bool preserveCatch=false) {
            if(ctx.m_nSims>=ceiling||!TimeLeft(ctx))return false;
            braking.m_BrakeInto.reset();
            if(normalMode)braking.m_BrakeInto=normalMode==1?
                -(fallback.states[0].m_vecVelocity.m_x*ctx.m_flNormal[0]+fallback.states[0].m_vecVelocity.m_y*ctx.m_flNormal[1]):0.;
            auto candidate=fallback;
            if(!preserveCatch) {
                candidate.inputs[0]=LumiaBrakeInput(braking,push,strength);
                candidate.inputs[0].m_bCrouch=fallback.inputs[0].m_bCrouch;
            }
            candidate.states={};candidate.vertical={};
            if(preserveCatch)candidate.states[0]=fallback.states[0];
            candidate.count=(std::max)(candidate.count,3);
            ++d.trials;
            if(preserveCatch)++d.prefix_trials;
            if(normalMode)++d.normal_trials;
            const bool verified=LumiaTrial(braking,candidate,preserveCatch?3:2,push,strength);
            ctx.m_nSims=braking.m_nSims;ctx.m_bTimeOut=braking.m_bTimeOut;
            if(!verified) {
                ++d.path_rejections;
                if(!d.first_brake_failure.valid&&candidate.failure.valid)d.first_brake_failure=candidate.failure;
                return !host().operation_failed&&!host().fault;
            }
            if(candidate.catch_tick!=0||candidate.score.quality!=3){++d.support_rejections;return true;}
            ++d.supported_trials;
            const double terminal=speed(candidate.states[candidate.count-1]);
            const double candidateGap=gap_error(candidate);
            const double terminalGap=std::fabs(EndGap(ctx,candidate.states[candidate.count-1])-target);
            if(!d.best_brake_valid||terminal<d.best_brake_speed) {
                d.best_brake_valid=true;d.best_brake_speed=terminal;d.best_brake_first=speed(candidate.states[0]);
                d.best_brake_gap=candidateGap;d.best_brake_terminal_gap=terminalGap;
            }
            const bool strictGap=candidateGap<=envelope&&terminalGap<=tolerance;
            const bool recoveringGap=!strictGap&&candidateGap+gapCell<baselineGap&&terminalGap+gapCell<baselineTerminalGap&&
                std::fabs(EndGap(ctx,candidate.states[0])-target)<=(std::max)(envelope,baselineFirstGap);
            const double firstGap=EndGap(ctx,candidate.states[0]);
            const double baselineDrift=std::fabs(EndGap(ctx,fallback.states[fallback.count-1])-EndGap(ctx,fallback.states[0]));
            const bool stableGap=!strictGap&&!recoveringGap&&candidateGap<=(std::max)(envelope,baselineGap)+gapCell&&
                terminalGap<=(std::max)(tolerance,baselineTerminalGap)+gapCell&&
                std::fabs(firstGap-target)<=(std::max)(envelope,baselineFirstGap)+gapCell&&
                std::fabs(EndGap(ctx,candidate.states[candidate.count-1])-firstGap)<=(std::max)(tolerance,baselineDrift)+gapCell;
            if(!strictGap&&!recoveringGap&&!stableGap) {
                ++d.gap_rejected;return true;
            }
            if(recoveringGap)++d.gap_recovery_candidates;
            if(stableGap)++d.stable_gap_candidates;
            if(speed(candidate.states[0])>(std::max)(d.speed,speed(fallback.states[0]))+.1){++d.speed_rejections;return true;}
            const double distance=travel(candidate);
            const bool bothTerminalStopped=terminal<=.1&&d.forecast_speed<=.1;
            const bool sameTerminal=bothTerminalStopped||std::fabs(terminal-d.forecast_speed)<=.000001;
            const bool provesContinuation=selected.score.quality<3&&(terminal<=.1||terminal+.000001<d.forecast_speed);
            if(provesContinuation||(stopped(candidate)&&!d.predicted_stopped)||(!bothTerminalStopped&&terminal+.000001<d.forecast_speed)||
               (sameTerminal&&distance+tolerance<d.path_travel)||
               (sameTerminal&&distance<=d.path_travel+tolerance&&
                   (candidateGap+gapCell<d.forecast_gap_error||
                    (candidateGap<=d.forecast_gap_error+gapCell&&speed(candidate.states[0])+.000001<d.first_speed)))) {
                selected=candidate;d.improved=true;d.selected_gap_recovery=recoveringGap;d.selected_stable_gap=stableGap;
                d.selected_prefix=preserveCatch;d.selected_pressure=push;d.selected_strength=strength;
                d.selected_normal_mode=normalMode;d.normal_target=braking.m_BrakeInto.value_or((ctx.m_flGap-target)*64.);
                ++d.improvements;describe();
                if(d.predicted_stopped)return false;
            } else ++d.no_gain;
            return true;
    };
    const double acceleration=2.*ctx.m_flAccel;
    const float cellPressure=acceleration>0?float(std::clamp(std::fabs(ctx.m_flSpacing)*64./acceleration,.000001,.01)):.000001f;
    for(float push:{0.f,1.f,.5f})if(!consider(push,1.f,0))return;
    for(int mode:{1,2})if(!consider(0.f,1.f,mode))return;
    if(fallback.count<3) {
        for(float push:{0.f,.5f,1.f})if(!consider(push,1.f,0,true))return;
        for(int mode:{1,2})for(float push:{0.f,cellPressure})
            if(!consider(push,1.f,mode,true))return;
    }
    for(int mode:{1,2})for(float push:{0.f,-cellPressure,cellPressure})for(float strength:{1.f,.5f}) {
        if(push==0.f&&strength==1.f)continue;
        if(!consider(push,strength,mode))return;
    }
    for(float push:{0.f,.00001f,.0001f,.001f,.01f,.1f,.3f,1.f}) {
        for(float strength:{1.f,.5f,.25f}) {
            if((push==0.f||push==1.f)&&strength==1.f)continue;
            if(!consider(push,strength,0))return;
        }
    }
}

auto CTextureBug::LumiaRise(Context_t& ctx,LumiaPath_t& path) -> bool
{
    if(!ctx.m_bStationary||!TimeLeft(ctx)||ctx.m_nSims>=84)return false;
    auto& d=decision().rise;d.requested=true;
    const double remaining=std::clamp(double(Settings::Misc::LumiaTextureBugSearchMs),.5,50.)-ctx.m_Timer.Ms();
    d.allowance=(std::min)(2.5,(std::max)(0.,remaining)*.4);
    const unsigned steps=unsigned((std::max)(0,(std::min)(64,LUMIA_STEP_CAP-host().sample.steps-12)));
    const unsigned trials=unsigned((std::max)(0,(std::min)(24,LUMIA_TRIAL_CAP-ctx.m_nSims-12)));
    const unsigned traces=unsigned((std::max)(0,(std::min)(96,SolaceMove::TracesLeft()-16)));
    auto proposal=solace_port::acquire_rise(ctx.m_pCmd,ctx.m_pPawn,host().movement,ctx.m_pController,host().actor,host().sequence,
                                           d.allowance,trials,steps,traces);
    ctx.m_nSims+=int(proposal.trials);decision().evaluated+=int(proposal.trials);host().sample.steps+=int(proposal.steps);
    if(proposal.traces&&!SolaceMove::TakeTrace(int(proposal.traces)))proposal.fault=true;
    d.proposed=proposal.valid;d.fault=proposal.fault;d.limited=proposal.limited;d.trials=proposal.trials;d.steps=proposal.steps;d.traces=proposal.traces;
    d.milliseconds=proposal.milliseconds;d.reason=proposal.reason;d.yaw=proposal.yaw;d.key=proposal.key;d.when=proposal.when;
    if(proposal.fault){host().fault=host().operation_failed=true;host().sample.reason=proposal.reason;return false;}
    if(!proposal.valid)return false;
    if(!std::isfinite(proposal.yaw)||!std::isfinite(proposal.key)||std::fabs(proposal.key)>1.f||
       !std::isfinite(proposal.when)||!std::isfinite(proposal.phase_yaw)) {
        d.reason="Rise proposal input is nonfinite or outside movement limits";return false;
    }
    const double alignment=proposal.normal[0]*ctx.m_flNormal[0]+proposal.normal[1]*ctx.m_flNormal[1];
    if(!std::isfinite(proposal.plane)||alignment<.9999||std::fabs(proposal.plane-ctx.m_flPlane)>.125) {
        d.reason="Rise proposal belongs to a different wall frame";return false;
    }
    auto next=ctx;next.m_bRiseAssisted=true;next.m_RiseProposal=proposal;
    path={};path.count=1;path.rise_assisted=true;path.rise_jump_tick=proposal.jump_tick;
    auto& input=path.inputs[0];input.m_flYaw=proposal.yaw;input.m_flKey=proposal.key;
    input.m_flPhaseWhen=proposal.when;input.m_flPhaseYaw=proposal.phase_yaw;
    const bool valid=LumiaTrial(next,path)&&path.catch_tick==0&&path.score.quality>=2&&
        (path.vertical[0].supported||path.vertical[0].rise_supported);
    ctx.m_nSims=next.m_nSims;
    if(!valid){d.reason="Rise source input failed AirStuck native revalidation";return false;}
    d.verified=d.selected=true;d.reason="Rise catch revalidated; testing stationary brakes";
    d.height_gain=path.states[0].m_vecOrigin.m_z-ctx.m_vecOrigin.m_z;d.vertical_saving=path.vertical[0].saved_vz;
    ctx.m_bRiseAssisted=true;ctx.m_RiseProposal=proposal;return true;
}

auto CTextureBug::LumiaUpdateAnchor(Context_t& ctx,bool holding,bool consecutive) -> void
{
    auto& d=decision().anchor;
    d.tolerance=(std::max)(.0001,std::isfinite(ctx.m_flSpacing)?4.*std::fabs(ctx.m_flSpacing):0.);
    const bool observed=consecutive&&holding&&m_LumiaRoute.vertical[0].supported&&
        std::isfinite(ctx.m_flGap)&&std::isfinite(ctx.m_flPlane)&&
        std::isfinite(ctx.m_flNormal[0])&&std::isfinite(ctx.m_flNormal[1]);
    if(!observed) {
        d.reset=m_LumiaAnchor.valid;
        if(m_LumiaAnchor.valid||!holding||!consecutive)m_HoldGap.reset();
        m_LumiaAnchor={};return;
    }
    const bool same=m_LumiaAnchor.valid&&std::fabs(ctx.m_flNormal[0]-m_LumiaAnchor.normal[0])<=.000001f&&
        std::fabs(ctx.m_flNormal[1]-m_LumiaAnchor.normal[1])<=.000001f&&std::fabs(ctx.m_flPlane-m_LumiaAnchor.plane)<=d.tolerance;
    if(!same) {
        d.reset=m_LumiaAnchor.valid;d.reason=d.reset?"Wall frame changed; target observed again":"Target established from real supported root";
        m_LumiaAnchor={true,ctx.m_flGap,ctx.m_flPlane,{ctx.m_flNormal[0],ctx.m_flNormal[1]}};
    } else d.reason="Holding target retained";
    m_HoldGap=m_LumiaAnchor.gap;
    d.active=true;d.gap=m_LumiaAnchor.gap;d.root_error=ctx.m_flGap-d.gap;
}

auto CTextureBug::LumiaPreventDrift(Context_t& ctx,LumiaPath_t& selected) -> void
{
    auto& d=decision().anchor;
    if(!m_LumiaAnchor.valid||selected.count<3||selected.catch_tick!=0||selected.score.quality!=3)return;
    const double cell=(std::max)(.00000001,std::fabs(ctx.m_flSpacing)*.5);
    auto error=[&](const LumiaPath_t& path) {
        double worst=0;
        for(int i=0;i<path.count;++i)worst=(std::max)(worst,EndGap(ctx,path.states[i])-m_LumiaAnchor.gap);
        return worst;
    };
    auto stable=[&](const LumiaPath_t& path) {
        const double first=EndGap(ctx,path.states[0]);
        return first<=ctx.m_flGap+cell&&
            error(path)<=((std::max)(ctx.m_flGap,m_LumiaAnchor.gap+d.tolerance)-m_LumiaAnchor.gap)+cell&&
            EndGap(ctx,path.states[path.count-1])<=first+cell;
    };
    auto describe=[&] {
        d.selected_error=error(selected);d.stabilized=stable(selected);
        d.first_error=EndGap(ctx,selected.states[0])-ctx.m_flGap;
        d.terminal_error=EndGap(ctx,selected.states[selected.count-1])-ctx.m_flGap;
    };
    double safest=error(selected);d.forecast_error=safest;describe();
    if(d.stabilized)return;
    d.preventive=true;
    std::array<Input_t,20> pool{};const int size=LumiaHoldCandidates(ctx,selected.inputs[0],pool);
    const auto baseline=selected;
    const int ceiling=(std::min)(LUMIA_TRIAL_CAP,ctx.m_nSims+32);
    for(int i=0;i<size&&ctx.m_nSims<ceiling&&TimeLeft(ctx);++i) {
        for(bool feedback:{true,false}) {
            if(ctx.m_nSims>=ceiling||!TimeLeft(ctx))break;
            if(!feedback&&InputKey(pool[i])==InputKey(baseline.inputs[0]))continue;
            auto candidate=baseline;candidate.inputs[0]=pool[i];candidate.states={};candidate.vertical={};
            ++d.trials;if(feedback)++d.suffix_trials;
            if(pool[i].m_flPhaseWhen>0)++decision().timed_candidates;else ++decision().pressure_candidates;
            if(!LumiaTrial(ctx,candidate,feedback)) {
                if(host().operation_failed||host().fault)return;
                continue;
            }
            if(candidate.catch_tick!=0||candidate.score.quality!=3)continue;
            const double next=error(candidate);const bool stabilized=stable(candidate);
            const bool preferred=stabilized&&!d.stabilized;
            const bool improves=stabilized==d.stabilized&&next+cell<safest&&
                EndGap(ctx,candidate.states[0])<=EndGap(ctx,selected.states[0]);
            if((preferred||improves)&&LumiaTravelReplacement(ctx,candidate,selected)) {
                candidate.branch="Gap stabilization";
                selected=candidate;safest=next;d.improved=true;describe();
                if(d.stabilized)return;
            }
        }
    }
}

auto CTextureBug::LumiaObserve(Context_t& ctx) -> void
{
    const unsigned command=GetCL_Command()->GetNumber();
    if(m_ObservedCommand&&*m_ObservedCommand==command)return;
    m_ObservedCommand=command;
    auto& d=decision();
    const bool consecutive=m_LumiaCommand+1==command&&m_LumiaRoute.count>0;
    const auto& expected=m_LumiaRoute.states[0];
    const auto& expectedMotion=m_LumiaRoute.vertical[0];
    const bool upperHeld=expectedMotion.supported&&expectedMotion.upper&&!expectedMotion.lower&&
        ctx.m_vecOrigin.m_z==expected.m_vecOrigin.m_z&&ctx.m_vecVelocity.m_z==expected.m_vecVelocity.m_z;
    const bool holding=consecutive&&(std::fabs(ctx.m_vecVelocity.m_z)<=ctx.m_flFallFloor||upperHeld)&&ctx.m_flGap>=-.03125&&ctx.m_flGap<=.125;
    LumiaUpdateAnchor(ctx,holding,consecutive);
    d.holding=holding;d.hold_gap=m_HoldGap.value_or(ctx.m_flGap);
    m_LumiaLiveHeld=holding?m_LumiaLiveHeld+1:0;
    d.live_hold_ticks=m_LumiaLiveHeld;
    d.sustained=m_LumiaLiveHeld>=3;
    auto& stationary=d.stationary;stationary.enabled=ctx.m_bStationary;
    stationary.speed=std::hypot(double(ctx.m_vecVelocity.m_x),double(ctx.m_vecVelocity.m_y));
    const bool observedStopped=ctx.m_bStationary&&holding&&expectedMotion.supported&&
        !(PawnFlags(ctx.m_pPawn)&FL_ONGROUND)&&
        stationary.speed<=.1&&std::fabs(ctx.m_vecOrigin.m_z-expected.m_vecOrigin.m_z)<=.001&&
        std::hypot(double(ctx.m_vecOrigin.m_x)-expected.m_vecOrigin.m_x,double(ctx.m_vecOrigin.m_y)-expected.m_vecOrigin.m_y)<=.01;
    const bool sameStation=m_StationaryOrigin&&
        std::fabs(ctx.m_vecOrigin.m_z-m_StationaryOrigin->m_z)<=.001&&
        std::hypot(double(ctx.m_vecOrigin.m_x)-m_StationaryOrigin->m_x,double(ctx.m_vecOrigin.m_y)-m_StationaryOrigin->m_y)<=.01;
    if(!observedStopped){m_StationaryTicks=0;m_StationaryOrigin.reset();}
    else if(!sameStation){m_StationaryTicks=1;m_StationaryOrigin=ctx.m_vecOrigin;}
    else ++m_StationaryTicks;
    stationary.ticks=m_StationaryTicks;stationary.confirmed=m_StationaryTicks>=3;
    if(ctx.m_bStationary){if(m_StationaryTicks==3)Notify("AirStuck holding");}
    else if(m_LumiaLiveHeld==3) {
        // The prior published input produced this observed hold. Do not use
        // the current view or the later candidate selected below.
        m_bHitThisTick=true;
        if(Settings::Misc::TextureBugChatLog&&m_HitInput.valid&&m_HitInput.command+1==command)
            NotifyHit(hit_message(m_HitInput).c_str());
    }

}

auto CTextureBug::LumiaSearch(Context_t &ctx) -> void
{
    auto &d=decision();d.phase="Lumia continuation search";
    LumiaRecordTravel(ctx,{});
    const unsigned command=GetCL_Command()->GetNumber();
    const bool consecutive=m_LumiaCommand+1==command&&m_LumiaRoute.count>0;
    const bool retained=consecutive&&m_LumiaRoute.count>=3;
    const auto& witnessed=m_LumiaRoute.states[0];
    bool riseContinuation=retained&&ctx.m_bStationary&&m_LumiaRoute.rise_assisted&&ctx.m_vecVelocity.m_z>0&&
        witnessed.m_bValid&&host().root.duck==witnessed.m_flDuck&&LumiaSameHull(ctx.m_Hull,witnessed.m_Hull);
    for(int axis=0;axis<3;++axis)riseContinuation&=(&ctx.m_vecOrigin.m_x)[axis]==(&witnessed.m_vecOrigin.m_x)[axis]&&
        (&ctx.m_vecVelocity.m_x)[axis]==(&witnessed.m_vecVelocity.m_x)[axis];
    LumiaObserve(ctx);
    const bool holding=d.holding;

    Input_t seed=holding?m_Input:ctx.m_Default;
    if((!holding||m_LumiaRoute.count<3)&&!riseContinuation) {
        ctx.m_bLumiaSeed=true;Plan(ctx);ctx.m_bLumiaSeed=false;ctx.m_bTimeOut=false;
        if(ctx.m_bHave)seed=ctx.m_Plan;
    }
    d.phase="Lumia continuation search";
    const bool approach=ctx.m_bHave&&!ctx.m_bCatch&&!holding;
    const bool seedCaught=ctx.m_bHave&&ctx.m_bCatch;
    const auto approachInput=ctx.m_Plan;
    const double approachGap=ctx.m_flPlanGap;
    ctx.m_bHave=ctx.m_bCatch=false;
    LumiaPath_t best,currentCatch;
    auto trial=[&](LumiaPath_t& path) {
        const int before=ctx.m_nSims;
        const bool ok=LumiaTrial(ctx,path);
        if(ctx.m_nSims>before&&!host().operation_failed&&!host().fault&&path.catch_tick==0&&path.score.quality>=2&&
           path.states[0].m_bValid&&path.vertical[0].supported&&LumiaTravelStep(ctx,ctx.m_vecOrigin,path.states[0])) {
            // Only the first, completed and supported command is retained.
            // Failed/unrun follow-ups are never labeled a verified hold.
            LumiaPath_t measured;measured.count=1;measured.catch_tick=0;measured.branch=path.branch;
            measured.inputs[0]=path.inputs[0];measured.states[0]=path.states[0];measured.vertical[0]=path.vertical[0];
            measured.score.quality=2;measured.score.key=InputKey(measured.inputs[0]);
            const auto& v=measured.states[0].m_vecVelocity;
            if(measured.score.observe(v.m_x,v.m_y,ctx.m_flTangent[0],ctx.m_flTangent[1],d.coders)&&
               (!currentCatch.count||better(measured.score,currentCatch.score)))currentCatch=measured;
        }
        return ok;
    };
    auto accept=[&](const LumiaPath_t &path) {
        if(path.score.quality==3&&LumiaTravelSafe(ctx,path)&&(!best.count||better(path.score,best.score)))best=path;
    };
    auto publish=[&] {
        if(!best.count||!LumiaTravelSafe(ctx,best)){++d.travel.rejected;return;}
        if(ctx.m_bStationary) {
            LumiaBrake(ctx,best);
            if(host().operation_failed||host().fault)return;
        }
        best.rise_assisted=ctx.m_bRiseAssisted;
        if(best.rise_assisted)best.rise_jump_tick=ctx.m_RiseProposal.jump_tick;
        ctx.m_bHave=true;ctx.m_bCatch=best.catch_tick==0;ctx.m_Plan=best.inputs[0];ctx.m_flPlanGap=EndGap(ctx,best.states[0]);
        ctx.m_flPlanApproach=ctx.m_flGap-ctx.m_flPlanGap;
        d.selected=best.score;d.path_ticks=best.count;d.retained_hold=holding&&best.score.quality==3;
        d.hold_lost=retained&&best.score.quality!=3;
        d.current_catch=best.score.quality==2;
        d.crouch.selected=best.inputs[0].m_bCrouch;
        d.crouch.selected_duck=best.states[0].m_flDuck;
        d.crouch.selected_height=best.states[0].m_flHullHeight;
        d.vertical_count=best.count;
        LumiaRecordTravel(ctx,best);
        for(int i=0;i<best.count;++i)d.vertical_ticks[i]=best.vertical[i];
        m_LumiaRoute=best;m_LumiaCommand=command;
    };
    auto extension_context=[&](const LumiaPath_t &path) {
        Context_t next=ctx;
        if(path.count) {
            const auto &s=path.states[path.count-1];next.m_vecOrigin=s.m_vecOrigin;next.m_vecVelocity=s.m_vecVelocity;
            if(s.m_bHullMeasured)next.m_Hull=s.m_Hull;
            if(ctx.m_bStanceSearch&&s.m_bHullValid) {
                next.m_Hull=s.m_Hull;next.m_AirResponse=s.m_AirResponse;
                if(s.m_AirResponse.valid){next.m_flAccel=s.m_AirResponse.acceleration*.5f;next.m_flWishCap=s.m_AirResponse.wishcap;}
            }
            next.m_flGap=EndGap(ctx,s);next.m_flInto=-(s.m_vecVelocity.m_x*ctx.m_flNormal[0]+s.m_vecVelocity.m_y*ctx.m_flNormal[1]);
            next.m_flReferenceYaw=path.inputs[path.count-1].m_bOriginal?ctx.m_flCameraYaw:path.inputs[path.count-1].m_flYaw;
            next.m_flAlongSigned=s.m_vecVelocity.m_y*ctx.m_flNormal[0]-s.m_vecVelocity.m_x*ctx.m_flNormal[1];
        }
        return next;
    };

    // Warm continuation is checked as a whole against the fresh root. Extend
    // it before reuse so the horizon does not shrink by one on every command.
    auto first_failure=[&](const LumiaPath_t& path) {
        if(d.first_hold_failure.valid||!path.failure.valid)return;
        d.first_hold_failure=path.failure;auto& f=d.first_hold_failure;
        f.root={ctx.m_vecOrigin.m_x,ctx.m_vecOrigin.m_y,ctx.m_vecOrigin.m_z};
        const auto& expected=m_LumiaRoute.states[0];f.expected_valid=expected.m_bValid;
        f.expected_root={expected.m_vecOrigin.m_x,expected.m_vecOrigin.m_y,expected.m_vecOrigin.m_z};
        f.expected_velocity={expected.m_vecVelocity.m_x,expected.m_vecVelocity.m_y,expected.m_vecVelocity.m_z};
    };
    LumiaPath_t blocked;
    auto extend_prefix=[&](LumiaPath_t prefix,int ceiling=LUMIA_TRIAL_CAP) {
        if(ctx.m_bStationary&&prefix.catch_tick>=0)ceiling=(std::min)(ceiling,84);
        if(ctx.m_bStationary&&best.count&&best.catch_tick==0&&best.score.quality==3)return;
        while(prefix.count<LUMIA_HORIZON&&ctx.m_nSims<ceiling&&TimeLeft(ctx)) {
            const auto next=extension_context(prefix);
            std::array<Input_t,20> candidates{};
            const int size=LumiaHoldCandidates(next,prefix.inputs[prefix.count-1],candidates);
            LumiaPath_t chosen;
            for(int i=0;i<size&&ctx.m_nSims<ceiling&&TimeLeft(ctx);++i) {
                auto extended=prefix;extended.inputs[extended.count++]=candidates[i];
                if(candidates[i].m_flPhaseWhen>0)++d.timed_candidates;else ++d.pressure_candidates;
                if(!trial(extended)) {
                    if(retained){first_failure(extended);if(!blocked.count)blocked=extended;}
                    if(host().operation_failed||host().fault)return;continue;
                }
                accept(extended);
                if(ctx.m_bStationary&&best.count&&best.catch_tick==0&&best.score.quality==3)return;
                if(!chosen.count||better(extended.score,chosen.score))chosen=extended;
                // Once contact is present, advance this supported prefix to
                // its proof horizon before ranking more same-depth siblings.
                if(extended.catch_tick>=0)break;
            }
            if(!chosen.count)break;
            prefix=chosen;
        }
    };
    if(retained&&TimeLeft(ctx)) {
        if(riseContinuation) {
            ctx.m_bRiseAssisted=true;ctx.m_RiseProposal={};ctx.m_RiseProposal.jump_tick=m_LumiaRoute.rise_jump_tick;
            for(int axis=0;axis<3;++axis) {
                ctx.m_RiseProposal.origin[axis]=(&m_LumiaRoute.states[1].m_vecOrigin.m_x)[axis];
                ctx.m_RiseProposal.velocity[axis]=(&m_LumiaRoute.states[1].m_vecVelocity.m_x)[axis];
            }
            d.stationary.rise_continuation=true;
        }
        LumiaPath_t shortFallback;
        LumiaPath_t warm;warm.count=m_LumiaRoute.count-1;warm.branch="Warm continuation";
        for(int n=0;n<warm.count;++n)warm.inputs[n]=m_LumiaRoute.inputs[n+1];
        d.warm_checked=true;d.warm_valid=trial(warm);
        if(d.warm_valid) {
            accept(warm);
            const int repairReserve=(std::min)(12,(std::max)(0,LUMIA_TRIAL_CAP-ctx.m_nSims)/2);
            extend_prefix(warm,LUMIA_TRIAL_CAP-repairReserve);
            if(best.count&&!host().operation_failed&&!host().fault) {
                if(best.count==LUMIA_HORIZON||!blocked.count) {
                    if(!ctx.m_bStationary)LumiaPreventDrift(ctx,best);
                    if(!host().operation_failed&&!host().fault)publish();
                    return;
                }
                // A witnessed short route is a fallback, not a reason to skip
                // repair of the already measured failing next command.
                shortFallback=best;best={};
            }
        }
        if(riseContinuation){ctx.m_bRiseAssisted=false;ctx.m_RiseProposal={};}
        // A valid short prefix can still have no viable next step. Repair the
        // complete failed extension, including an earlier causal input, instead
        // of discarding the prefix and restarting a wide entry search.
        auto repairBase=d.warm_valid?blocked:warm;
        if(repairBase.count) {
            if(!d.warm_valid)first_failure(warm);
            d.extension_blocked=d.warm_valid;
            // Repair the earliest failed future input first, then the current
            // one. Clear only the intentionally changed suffix; an unchanged
            // prefix must still pass exact native replay checks.
            const double allowance=std::clamp(double(Settings::Misc::LumiaTextureBugSearchMs),.5,50.);
            const double now=ctx.m_Timer.Ms();
            const double repairDeadline=now+(std::max)(0.,allowance-now)*(d.extension_blocked?.6:.4);
            const int failed=repairBase.failure.tick>0&&repairBase.failure.tick<repairBase.count?repairBase.failure.tick:0;
            const int first=d.extension_blocked?(std::max)(0,failed-1):failed;
            const int locations[2]{first,0};
            for(int n=0;n<(first?2:1)&&!best.count&&!host().operation_failed&&!host().fault;++n) {
                const int index=locations[n];auto prefix=repairBase;prefix.count=index;
                const auto next=extension_context(prefix);
                std::array<Input_t,20> candidates{};const int size=LumiaHoldCandidates(next,repairBase.inputs[index],candidates);
                for(int i=0;i<size&&d.repair_attempts<16&&TimeLeft(ctx)&&ctx.m_Timer.Ms()<repairDeadline;++i) {
                    if(InputKey(candidates[i])==InputKey(repairBase.inputs[index]))continue;
                    auto repaired=repairBase;repaired.inputs[index]=candidates[i];repaired.branch="Continuation repair";
                    for(int tick=index;tick<repaired.count;++tick)repaired.states[tick]={};
                    ++d.repair_attempts;
                    if(candidates[i].m_flPhaseWhen>0)++d.timed_candidates;else ++d.pressure_candidates;
                    if(d.extension_blocked)++d.backtrack_trials;
                    if(!trial(repaired)) {if(host().operation_failed||host().fault)break;continue;}
                    accept(repaired);
                    // A shifted three-input route has only two inputs left.
                    // Prove continuation before considering its repair usable.
                    extend_prefix(repaired);
                    if(best.count) {
                        d.repair_success=true;break;
                    }
                }
            }
            if(d.repair_attempts>=16)d.repair_stop|=1;
            if(ctx.m_Timer.Ms()>=repairDeadline)d.repair_stop|=2;
            if(host().operation_failed||host().fault)d.repair_stop|=4;
        }
        if(!best.count&&shortFallback.count&&!host().operation_failed&&!host().fault) {
            best=shortFallback;d.anchor.short_fallback=true;
        }
        if(best.count&&!host().operation_failed&&!host().fault) {
            if(!ctx.m_bStationary)LumiaPreventDrift(ctx,best);
            if(!host().operation_failed&&!host().fault)publish();
            return;
        }
    }
    if(host().operation_failed||host().fault) {d.hold_lost=retained;return;}

    // Healthy verified routes returned above. Only a recently observed catch
    // whose ordinary continuation failed enters this bounded recovery search.
    if(consecutive&&holding&&TimeLeft(ctx)) {
        std::array<Input_t,16> recovery{};const int size=LumiaRecoveryCandidates(ctx,recovery);
        const int ceiling=(std::min)(LUMIA_TRIAL_CAP,ctx.m_nSims+16);
        for(int i=0;i<size&&ctx.m_nSims<ceiling&&TimeLeft(ctx);++i) {
            LumiaPath_t path;path.count=1;path.inputs[0]=recovery[i];
            const double angle=recovery[i].m_flYaw*.0174532925199433;
            const double along=recovery[i].m_flKey*(-std::sin(angle)*ctx.m_flTangent[0]+std::cos(angle)*ctx.m_flTangent[1]);
            path.branch=along<-.001?"Brake recovery":"Pressure recovery";
            ++d.pressure_recovery_trials;
            if(!trial(path))continue;
            if(path.score.quality!=2)continue;
            ++d.pressure_recovery_catches;extend_prefix(path,ceiling);
            if(host().operation_failed||host().fault){d.hold_lost=retained;return;}
            if(best.count){d.pressure_recovery_success=true;publish();return;}
        }
    }
    if(host().operation_failed||host().fault){d.hold_lost=retained;return;}

    if(ctx.m_bStationary&&seedCaught&&TimeLeft(ctx)) {
        LumiaPath_t supported;supported.count=3;
        std::fill_n(supported.inputs.begin(),3,seed);
        if(trial(supported))accept(supported);
        if(best.count&&!host().operation_failed&&!host().fault){publish();return;}
        if(currentCatch.count&&!host().operation_failed&&!host().fault){best=currentCatch;publish();return;}
    }
    if(host().operation_failed||host().fault)return;
    LumiaPath_t rising;
    if(LumiaRise(ctx,rising)){best=rising;publish();return;}
    if(host().operation_failed||host().fault)return;

    std::array<Input_t,40> entry{};
    int entryCount;
    if(retained) {
        std::array<Input_t,20> pool{};entryCount=LumiaHoldCandidates(ctx,seed,pool);
        std::copy_n(pool.begin(),entryCount,entry.begin());
    } else entryCount=LumiaCandidates(ctx,seed,entry);
    for(int i=1;i<entryCount;++i)if(InputKey(entry[i])==InputKey(seed)){std::swap(entry[0],entry[i]);break;}
    entryCount=(std::min)(entryCount,ctx.m_bAutoCrouch?40:ctx.m_bStanceSearch?28:24);
    // Protect entry coverage from speculative follow-ups. With a tight
    // remaining allowance, reserve only what can fit alongside catch proof.
    const int coverage=(std::min)(entryCount,(std::max)(4,(LUMIA_TRIAL_CAP-ctx.m_nSims)/2));
    auto entryBudget=[&] {
        if(!ctx.m_bStationary)return true;
        const double allowance=std::clamp(double(Settings::Misc::LumiaTextureBugSearchMs),.5,50.);
        return !currentCatch.count||(ctx.m_nSims<84&&ctx.m_Timer.Ms()<allowance*.8);
    };
    for(int entryStart=0;entryStart<entryCount&&entryBudget()&&TimeLeft(ctx);entryStart+=4) {
        const int entryEnd=(std::min)(entryStart+4,entryCount);
        const int cohortCeiling=(std::min)(LUMIA_TRIAL_CAP,ctx.m_nSims+12);
        const int futureCeiling=(std::min)(cohortCeiling,LUMIA_TRIAL_CAP-(std::max)(0,coverage-entryEnd));
        std::array<LumiaPath_t,LUMIA_WIDTH> beam{};int beamCount=1;
        ++d.entry_cohorts;
        for(int depth=0;depth<LUMIA_HORIZON&&beamCount&&entryBudget()&&TimeLeft(ctx)&&(!depth||ctx.m_nSims<futureCeiling);++depth) {
            std::array<LumiaPath_t,LUMIA_WIDTH> nextBeam{};int nextCount=0;
            auto keep=[&](const LumiaPath_t &path) {
                int at=0;while(at<nextCount&&!better(path.score,nextBeam[at].score))++at;
                if(at>=LUMIA_WIDTH)return;
                for(int j=(std::min)(nextCount,LUMIA_WIDTH-1);j>at;--j)nextBeam[j]=nextBeam[j-1];
                nextBeam[at]=path;nextCount=(std::min)(nextCount+1,LUMIA_WIDTH);
            };
            std::array<std::array<Input_t,40>,LUMIA_WIDTH> pools{};
            std::array<int,LUMIA_WIDTH> sizes{};int rounds=0;
            for(int b=0;b<beamCount;++b) {
                if(depth) {
                    const auto next=extension_context(beam[b]);std::array<Input_t,20> pool{};
                    sizes[b]=LumiaHoldCandidates(next,beam[b].inputs[beam[b].count-1],pool);
                    std::copy_n(pool.begin(),sizes[b],pools[b].begin());
                } else {
                    sizes[b]=entryEnd-entryStart;
                    std::copy_n(entry.begin()+entryStart,sizes[b],pools[b].begin());
                }
                rounds=(std::max)(rounds,sizes[b]);
            }
            // Spread the follow-up reserve between beam roots instead of
            // spending it on all eight siblings of only the first root.
            for(int i=0;i<rounds&&entryBudget()&&TimeLeft(ctx)&&(!depth||ctx.m_nSims<futureCeiling);++i) {
                for(int b=0;b<beamCount&&entryBudget()&&TimeLeft(ctx)&&(!depth||ctx.m_nSims<futureCeiling);++b) {
                    if(i>=sizes[b])continue;
                    const auto& input=pools[b][i];auto path=beam[b];path.inputs[path.count++]=input;
                    if(input.m_flPhaseWhen>0)++d.timed_candidates;else ++d.pressure_candidates;
                    if(depth)++d.future_trials;else ++d.entry_trials;
                    if(!trial(path))continue;
                    accept(path);
                    if(path.score.quality==3) {
                        extend_prefix(path);
                        if(!host().operation_failed&&!host().fault)publish();
                        return;
                    }
                    if(path.score.quality==2&&path.catch_tick+3<=LUMIA_HORIZON&&d.proof_bursts<3) {
                        ++d.proof_bursts;const int start=ctx.m_nSims;
                        const int visited=depth?entryEnd:entryStart+i+1;
                        const int proofCeiling=(std::min)({LUMIA_TRIAL_CAP-(std::max)(0,coverage-visited),cohortCeiling,start+10});
                        extend_prefix(path,proofCeiling);d.proof_trials+=ctx.m_nSims-start;
                        if(host().operation_failed||host().fault)return;
                        if(best.count){publish();return;}
                    }
                    if(path.catch_tick>=0||path.count+3<=LUMIA_HORIZON)keep(path);
                    else ++d.unprovable_prefixes;
                }
            }
            beam=nextBeam;beamCount=nextCount;
        }
    }
    if(best.count&&!host().operation_failed&&!host().fault){publish();return;}
    if(currentCatch.count&&!host().operation_failed&&!host().fault) {
        best=currentCatch;publish();return;
    }
    d.hold_lost=retained;
    m_LumiaRoute={};m_LumiaCommand=0;
    if(host().operation_failed||host().fault)return;
    if(approach&&(!ctx.m_bStanceSearch||TimeLeft(ctx))) {
        const auto measured=RunTrial(ctx,approachInput);
        bool face=!ctx.m_bStanceSearch;
        if(ctx.m_bStanceSearch&&measured.m_bValid&&!measured.m_bOnGround) {
            double plane=ctx.m_flPlane;
            face=measured.m_bHullValid&&HullPlane(ctx,measured.m_vecOrigin,ctx.m_flNormal,EndGap(ctx,measured),plane,&measured.m_Hull)&&std::fabs(plane-ctx.m_flPlane)<=.125;
        }
        if(measured.m_bValid&&!measured.m_bOnGround&&Classify(ctx,measured,approachInput)!=CLASS_CATCH&&face&&LumiaTravelStep(ctx,ctx.m_vecOrigin,measured)) {
            ctx.m_bHave=true;ctx.m_Plan=approachInput;ctx.m_flPlanGap=approachGap;
            d.selected.quality=1;d.selected.observe(measured.m_vecVelocity.m_x,measured.m_vecVelocity.m_y,ctx.m_flTangent[0],ctx.m_flTangent[1],d.coders);
            LumiaPath_t path;path.count=1;path.branch="Measured face approach";path.inputs[0]=approachInput;path.states[0]=measured;path.score=d.selected;
            path.vertical[0].face=ctx.m_bStanceSearch&&face;LumiaRecordTravel(ctx,path);
        }
    }
    if(!ctx.m_bHave)host().sample.reason=holding?"Lumia found no sustainable holding input; command preserved":"Lumia found no sustained catch; command preserved";
}
}
