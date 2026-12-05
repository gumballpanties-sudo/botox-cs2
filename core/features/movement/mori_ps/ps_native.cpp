#include "../solace_plan.h"
#include "../../prediction/run_command_trial.h"
#include "../../../../valve/functions/entity_system.h"
#include <array>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>
#undef min
#undef max
#include "native.h"
#include "ps_vars.h"
#include "transport.h"
#include "trace_cache.h"
#include "recovered/command_capture.h"
#include "recovered/replay.h"
#include "../mori_shared/native.h"

// Mori pixelsurf/native.cpp (its live machine-code path) on botox: the recovered Luxeware planner (recovered/pixel_search.cpp
// maps it) plans on a copied state, its collision callback is the game's own player trace, and every command it writes has to
// end its first tick where botox's RunCommandTrial (the game's RunCommand) ends it.
namespace mori::movement::pixelsurf
{
namespace
{
namespace r=recovered;
r::PixelControl controller;
std::mutex mutex;
Status latest;
Config configuration;bool configured{},owned{},fault{};unsigned actor{},sequence{};
std::string reason;
TraceCache collision_cache;
unsigned work_actor{},work_sequence{},work_callbacks{},work_traces{},work_intervals{},work_cache_hits{};
unsigned work_refresh_attempts{},work_refresh_queries{};double work_refresh_ms{};
double work_ms{};
// the stream the New witness passed, kept for the later passes over its command
struct Checked {bool valid{};unsigned actor{},sequence{};r::CommandFrame frame;r::ModelState state;r::ModelRules rules;};
Checked checked;
using Clock=std::chrono::steady_clock;
double milliseconds(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
struct Host
{
    CUserCmd *cmd{};CCSPlayerController *controller{};C_CSPlayerPawn *pawn{};void *movement{};
    std::vector<CUserCmd *> before;
    alignas(16) std::array<std::byte,0x48> movement_filter{};
    alignas(16) std::array<std::byte,0x48> surface_filter{};
    unsigned traces{},limit=16384;bool surface{};
    r::ModelState state;r::ModelRules rules;r::TraceContext trace;
    Status status;
};
// Mori uncached_trace: client TracePlayerBBox on the movement services' trace context, its CGameTrace read at build 14201 offsets
bool uncached_trace(void *user,const r::Vec3 *a,const r::Vec3 *b,const r::Hull *bounds,r::TraceResult *out,float *friction)
{
    auto &h=*static_cast<Host *>(user);
    ++h.status.native_queries;
    const auto &api=shared::trace_api();
    __try
    {
        alignas(16) unsigned char raw[0x110]{};
        if(*reinterpret_cast<void **>(static_cast<char *>(h.movement)+0x38)!=h.pawn)return false;
        api.hull(static_cast<char *>(h.movement)+api.context,raw,a,b,bounds,h.surface?h.surface_filter.data():h.movement_filter.data());
        std::memcpy(&out->end,raw+0x84,12);std::memcpy(&out->normal,raw+0x90,12);std::memcpy(&out->fraction,raw+0xac,4);
        out->all_solid=raw[0xbb];std::memcpy(&out->entity,raw+8,8);std::memcpy(out->contact_data.data()+8,raw+0x18,16);
        std::memcpy(&out->surface_index,raw+0xb4,4);const char *surface{};std::memcpy(&surface,raw,8);*friction=1;
        if(surface&&!shared::copy(surface+0x28,friction,4))return false;
        for(float v:{out->end.x,out->end.y,out->end.z,out->normal.x,out->normal.y,out->normal.z,*friction,out->fraction})if(!std::isfinite(v))return false;
        return out->fraction>=0&&out->fraction<=1&&*friction>=0;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool trace(void *user,const r::Vec3 *a,const r::Vec3 *b,const r::Hull *bounds,r::TraceResult *out,float *friction)
{
    auto &h=*static_cast<Host *>(user);
    if(!h.movement||++h.traces>h.limit)return false;
    return collision_cache.query(*a,*b,*bounds,h.surface,*out,*friction,[&](auto &value,float &f){return uncached_trace(user,a,b,bounds,&value,&f);});
}
bool surface_trace(void *user,const r::Vec3 *a,const r::Vec3 *b,const r::Hull *bounds,r::TraceResult *out,float *friction)
{auto &h=*static_cast<Host *>(user);h.surface=true;const bool ok=trace(user,a,b,bounds,out,friction);h.surface=false;return ok;}
void sincos(float v,float *s,float *c){*s=std::sin(v);*c=std::cos(v);}
bool filters(Host &h)
{
    const auto &api=shared::trace_api();if(!api.ready())return false;
    __try
    {
        const auto mask=api.mask(h.movement);if(!mask)return false;
        api.filter(h.movement_filter.data(),h.pawn,mask,11);
        h.surface_filter=h.movement_filter;std::uint64_t extra{};std::memcpy(&extra,h.surface_filter.data()+0x10,8);extra|=0x40000;
        std::memcpy(h.surface_filter.data()+0x10,&extra,8);return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
template<class T> bool field(const void *owner,const char *type,const char *name,T &out)
{
    const auto offset=SolacePort::Field(type,name);
    return owner&&offset&&shared::copy(static_cast<const char *>(owner)+offset,&out,sizeof(out));
}
r::ButtonWords words(const CUserCmd *cmd){return {cmd->ButtonState.Value,cmd->ButtonState.ValueChanged,cmd->ButtonState.ValueScroll};}
void report(Status value,const char *message)
{
    value.published_at=GetTickCount64()*.001;value.reason=nullptr;
    {std::lock_guard lock(mutex);latest=value;}
    static std::string last;static ULONGLONG at{};
    if(message&&last!=message&&SolacePort::Every(at,250)){last=message;MESSAGE_INFO("[ps] %s",message);}
}
// the player after one tick of the game's own movement (Mori TrialStep::after)
struct After {float origin[3]{},velocity[3]{},duck{};std::uint32_t flags{};};
bool read_after(const Host &h,After &out)
{
    if(!RunCommandTrial::PredictedOrigin(h.pawn,out.origin))return false;
    return field(h.pawn,"C_BaseEntity","m_vecAbsVelocity",out.velocity)&&field(h.pawn,"C_BaseEntity","m_fFlags",out.flags)&&
        field(h.movement,"CCSPlayer_MovementServices","m_flDuckAmount",out.duck);
}
// The recovered simulator remains a copied-state planning model. Every emitted
// command must reproduce its FIRST movement endpoint in the game's own
// RunCommand. This witness is not proof of the complete future surf.
bool commit(void *user,const r::CommandFrame &output)
{
    auto &h=*static_cast<Host *>(user);r::ModelState expected;
    auto begin=Clock::now();const bool private_ok=controller.simulate(h.trace,h.rules,h.state,output,expected);
    h.status.private_check_ms+=milliseconds(begin);
    if(!private_ok){reason="Recovered first-command simulation failed";return false;}
    Transaction guard(*h.cmd,&fault);if(guard.input.count<0)return false;
    begin=Clock::now();const bool published=publish(*h.cmd,output);
    h.status.transport_ms+=milliseconds(begin);
    if(!published)
    {reason="Recovered command rejected by current transport";return false;}
    After step;bool ran=false;
    begin=Clock::now();
    const int ticks=RunCommandTrial::Run(h.controller,h.pawn,h.cmd,h.before,1,[&](int)->bool{ran=read_after(h,step);return true;});
    h.status.native_check_ms+=milliseconds(begin);
    h.status.native_checked=ticks==1&&ran&&!fault;
    if(!h.status.native_checked){reason=fault?"Native rollback failed; reload required":"New native witness unavailable";return false;}
    const auto p=expected.read<r::Vec3>(0),v=expected.read<r::Vec3>(0xc);
    const auto distance=[](const float *a,r::Vec3 b){return std::sqrt((a[0]-b.x)*(a[0]-b.x)+(a[1]-b.y)*(a[1]-b.y)+(a[2]-b.z)*(a[2]-b.z));};
    h.status.position_error=distance(step.origin,p);h.status.velocity_error=distance(step.velocity,v);
    h.status.native_match=std::isfinite(h.status.position_error)&&std::isfinite(h.status.velocity_error)&&
        h.status.position_error<=.125f&&h.status.velocity_error<=2.f&&std::fabs(step.duck-expected.read<float>(0x44))<=.01f&&
        ((step.flags^expected.read<unsigned>(0x24))&3u)==0;
    if(!h.status.native_match){reason="Recovered/private first command differs from New prediction";return false;}
    // Restore caller input, then publish the exact checked stream. Native
    // bookkeeping is not allowed to mutate the command eventually emitted.
    begin=Clock::now();
    if(!guard.restore()){fault=true;reason="Input rollback failed; reload required";return false;}
    const bool emitted=publish(*h.cmd,output);
    h.status.transport_ms+=milliseconds(begin);if(!emitted)return false;
    checked.valid=true;checked.actor=actor;checked.sequence=h.status.sequence;
    checked.frame=output;checked.state=h.state;checked.rules=h.rules;
    return true;
}
void release_input(CUserCmd *cmd,C_CSPlayerPawn *pawn,void *movement)
{
    if(owned&&cmd&&cmd->CSGOUserCmd.BaseUserCmd&&pawn&&movement)
    {
        shared::physics::State_t state;float a{},b{};shared::physics::Vec_t impulses;std::uint64_t held[4]{};
        if(field(movement,"CPlayer_MovementServices","m_flCmdForwardMove",a)&&field(movement,"CPlayer_MovementServices","m_flCmdLeftMove",b)&&
           field(movement,"CPlayer_MovementServices","m_vecLastMovementImpulses",impulses)&&field(movement,"CPlayer_MovementServices","m_nButtons",held))
        {
            state.cmdMove={a,b,0};state.lastImpulses=impulses;
            state.buttons[0]=held[1];state.buttons[1]=held[2];state.buttons[2]=held[3];
            const auto *base=cmd->CSGOUserCmd.BaseUserCmd;shared::physics::CmdIn_t original{};
            original.f0=std::bit_cast<int>(base->ForwardMove);original.f4=std::bit_cast<int>(base->SideMove);
            original.yaw=base->ViewAngles?base->ViewAngles->Angle.y:0.f;original.pitch=base->ViewAngles?base->ViewAngles->Angle.x:0.f;
            original.buttons[0]=cmd->ButtonState.Value;original.buttons[1]=cmd->ButtonState.ValueChanged;original.buttons[2]=cmd->ButtonState.ValueScroll;
            shared::publish(*cmd,shared::release_command(state,original));
        }
    }
    owned=false;
}
}
bool needs_release(){return owned;}
void reset()
{
    controller.reset();owned=false;configured=false;actor=sequence=0;checked.valid=false;
    work_actor=work_sequence=work_callbacks=work_traces=work_intervals=work_cache_hits=0;work_ms=work_refresh_ms=0;work_refresh_attempts=work_refresh_queries=0;
    std::lock_guard lock(mutex);latest.owns=false;latest.edge_found=false;latest.caught=false;
}
void deactivate(CUserCmd *cmd,C_CSPlayerPawn *pawn,void *movement){release_input(cmd,pawn,movement);reset();}
Status diagnostics(){std::lock_guard lock(mutex);return latest;}
bool run(CUserCmd *cmd,CCSPlayerController *pc,C_CSPlayerPawn *pawn,void *movement,unsigned who,unsigned number,const Config &input)
{
    const auto start=Clock::now();auto cfg=input;normalize(cfg);
    if(!configured||actor!=who||configuration!=cfg||(sequence&&(number<sequence||number>sequence+1)))
    {controller.reset();configuration=cfg;configured=true;actor=who;}
    if(work_actor!=who||work_sequence!=number){work_actor=who;work_sequence=number;work_callbacks=work_traces=work_intervals=work_cache_hits=0;work_ms=work_refresh_ms=0;work_refresh_attempts=work_refresh_queries=0;}
    sequence=number;Host h;h.cmd=cmd;h.controller=pc;h.pawn=pawn;h.movement=movement;h.status.sequence=number;reason="No recovered PixelSurf plan";
    if(checked.sequence!=number)checked.valid=false;
    collision_cache.begin();
    auto finish=[&](bool accepted){if(!accepted&&owned)release_input(cmd,pawn,movement);owned=accepted;h.status.owns=accepted;h.status.fault=fault;
        h.status.milliseconds=milliseconds(start);work_ms+=h.status.milliseconds;++work_callbacks;work_traces+=h.status.native_queries;
        work_intervals+=h.status.intervals;work_cache_hits+=collision_cache.hits;
        work_refresh_ms+=h.status.refresh_ms;work_refresh_queries+=h.status.refresh_queries;work_refresh_attempts+=h.status.refresh_attempts;
        if(!accepted)checked.valid=false;
        report(h.status,reason.c_str());return accepted;};
    if(fault){reason="Native rollback failed; reload required";return finish(false);}
    if(!cmd||!cmd->CSGOUserCmd.BaseUserCmd||!pc||!pawn||!movement||number==0||number>unsigned(INT_MAX-256)){reason="Invalid PixelSurf movement context";return finish(false);}
    shared::physics::State_t state;shared::physics::MoveVars_t rules;const char *missing{};
    if(!shared::capture_reference(cmd,pc,pawn,movement,who,number,state,rules,h.before,missing)){reason=missing?missing:"Checked root unavailable";return finish(false);}
    if(!filters(h)){reason="Current collision bindings unavailable";return finish(false);}
    static_assert(offsetof(shared::physics::State_t,valid)==0x128&&sizeof(rules)==sizeof(r::ModelRules));
    std::memcpy(h.state.bytes.data(),&state,h.state.bytes.size());std::memcpy(h.rules.bytes.data(),&rules,h.rules.bytes.size());
    r::NativeSnapshot snapshot;snapshot.write<std::uint8_t>(0,1);snapshot.write<int>(8,state.tick);snapshot.write<int>(0xc,state.tickbase);
    snapshot.write<unsigned>(0x50,state.flags);snapshot.write<float>(0x64,state.duckAmount);snapshot.write<unsigned char>(0x60,state.ducked);
    snapshot.write<unsigned char>(0x61,state.ducking);snapshot.write<unsigned char>(0x58,2);snapshot.write<unsigned char>(0x140,1);
    const auto offset=SolacePort::Field("C_BaseModelEntity","m_Collision");
    const auto *collision=offset?reinterpret_cast<const char *>(pawn)+offset:nullptr;
    r::Vec3 mins,maxs;
    if(!field(collision,"CCollisionProperty","m_vecMins",mins)||!field(collision,"CCollisionProperty","m_vecMaxs",maxs)){reason="Current collision hull unavailable";return finish(false);}
    snapshot.write<r::Hull>(0x128,{mins,maxs});
    r::CommandFrame original;if(!r::capture_command(*cmd->CSGOUserCmd.BaseUserCmd,words(cmd),original))
    {reason="Unsupported native command stream";return finish(false);}
    h.trace={};h.trace.user=&h;h.trace.trace=trace;h.trace.sincos=sincos;auto surfaces=h.trace;surfaces.trace=surface_trace;
    const double refresh_limit=std::min(.75,double(cfg.planner.cpu_ms)*.25);
    const unsigned refresh_queries=std::min(512u,std::max(64u,unsigned(cfg.planner.intervals)/2));
    const r::Admission admission{std::max(0.,double(cfg.planner.cpu_ms)-work_ms),
        work_intervals<unsigned(cfg.planner.intervals)?unsigned(cfg.planner.intervals)-work_intervals:0,cfg.diagnostics,
        work_refresh_attempts<2?std::max(0.,refresh_limit-work_refresh_ms):0,
        work_refresh_queries<refresh_queries?refresh_queries-work_refresh_queries:0};
    const bool selected=controller.select(h.trace,surfaces,h.rules,snapshot,h.state,original,cfg.planner,int(number),state.tick,&h,commit,admission);
    const auto &status=controller.status();h.status.surfaces=status.surfaces;h.status.intervals=status.intervals;h.status.queries=status.queries;
    h.status.refresh_attempts=status.refresh_attempts;h.status.refresh_accepted=status.refresh_accepted;h.status.refresh_queries=status.refresh_queries;
    h.status.refresh_ms=status.refresh_ms;h.status.refresh_result=status.refresh_result;h.status.search_outcome=status.search_outcome;h.status.admission_rejections=status.admission_rejections;
    h.status.recovered_plan=status.selected_edge&&!status.approaching;
    h.status.edge_found=status.selected_edge;h.status.caught=status.hit&&selected;
    h.status.marker=make_marker(status.edge,h.state.read<r::Vec3>(0),status.target,status.predicted_arrival);
    if(selected)reason=status.approaching?"Always strafe: approaching locked edge; New witness passed; no surf plan":status.refresh_accepted?"Known-edge refresh; New first-command witness passed (future surf unverified)":"Recovered plan; New first-command witness passed (future surf unverified)";
    else if(reason=="No recovered PixelSurf plan")reason=status.reason;
    return finish(selected);
}
bool republish(CUserCmd *cmd,C_CSPlayerPawn *pawn,void *movement,unsigned who,unsigned number)
{
    if(!owned||fault||!checked.valid||checked.actor!=who||checked.sequence!=number||!cmd||!cmd->CSGOUserCmd.BaseUserCmd||!pawn||!movement)return false;
    r::CommandFrame current;if(!r::capture_command(*cmd->CSGOUserCmd.BaseUserCmd,words(cmd),current))return false;
    if(!r::input_changes(current,checked.frame))return true;
    // Mori replay_command: the checked movement tape on the cmd's current view, its fire / pitch events forwarded
    r::CommandFrame replay;if(!r::replay_command(checked.frame,current,replay))return false;
    if(r::input_changes(replay,checked.frame))
    {
        // the game has predicted this command already: no New witness here, the whole private next state has to match
        Host h;h.cmd=cmd;h.pawn=pawn;h.movement=movement;
        if(!filters(h))return false;
        h.trace={};h.trace.user=&h;h.trace.trace=trace;h.trace.sincos=sincos;collision_cache.begin();
        r::ModelState previous,next;
        if(!controller.simulate(h.trace,checked.rules,checked.state,checked.frame,previous)||
           !controller.simulate(h.trace,checked.rules,checked.state,replay,next)||!r::same_endpoint(previous,next))return false;
    }
    return publish(*cmd,replay);
}
}

using namespace SolacePort;

namespace MovementInternal
{
	namespace
	{
		bool HitShown = false;

		void* MovementOf(C_CSPlayerPawn* pPawn)
		{
			return pPawn ? Read<void*>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BasePlayerPawn", "m_pMovementServices"), nullptr) : nullptr;
		}
	}

	void PixelSurfRecode(CUserCmd* pCommand, const PreState& pre)
	{
		namespace ps = mori::movement::pixelsurf;
		if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
			return;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		void* movement = MovementOf(pPawn);
		const uint8_t moveType = pPawn ? Read<uint8_t>(reinterpret_cast<uintptr_t>(pPawn), Field("C_BaseEntity", "m_nActualMoveType"), 0) : 0;

		// Mori CMovement: dead / not walking suspends the feature without a release
		if (!pPawn || !pController || !pPawn->IsEntityAlive() || !movement || moveType != MOVETYPE_WALK)
		{
			ps::reset();
			mori::movement::shared::reset();
			HitShown = false;
			return;
		}

		// botox: run after an edgebug that took this command (Mori runs pixelsurf first, before it)
		const bool bind = Variables::Misc::PixelSurfRecode && Variables::Misc::PixelSurfRecodeKey.IsActive();
		if (!bind || pre.OnGround || EdgeBugActive || EdgeAssistMoves(pCommand->CommandNumber))
		{
			ps::deactivate(pCommand, pPawn, movement);
			HitShown = false;
			return;
		}

		ps::Config config;
		config.planner.strafe_to_edge = MoriPs::StrafeToEdge;
		config.planner.always_strafe = MoriPs::AlwaysStrafe;
		config.planner.speed_boost = MoriPs::SpeedBoost;
		config.planner.only_edges_ahead = MoriPs::LookAhead;
		config.planner.search_angle = MoriPs::SearchAngle;
		config.planner.search_steps = MoriPs::SearchSteps;
		config.planner.cpu_ms = MoriPs::CpuMs;
		config.planner.intervals = MoriPs::Intervals;
		config.diagnostics = false;
		config.hit_point = MoriPs::HitPoint;

		const unsigned actor = static_cast<unsigned>(EntitySystem::GetEntityIndex(pPawn));
		if (!ps::run(pCommand, pController, pPawn, movement, actor, pCommand->CommandNumber, config))
		{
			HitShown = false;
			return;
		}

		PixelRecodeActive = true;
		PixelSurfActive = true;

		const ps::Status status = ps::diagnostics();
		if (status.caught && !HitShown)
		{
			HitShown = true;
			MESSAGE_INFO("[ps] hit: edge (%.2f, %.2f) z %.2f", status.marker.a.x, status.marker.a.y, status.marker.center.z);
		}
		else if (!status.caught)
		{
			HitShown = false;
		}
	}

	bool OnPixelRecode()
	{
		// Mori: the pixelsurf is the first owner whenever its bind is active
		return Variables::Misc::PixelSurfRecode && Variables::Misc::PixelSurfRecodeKey.IsActive();
	}

	bool WritePixelSurfRecode(CUserCmd* pCommand)
	{
		if (!PixelRecodeActive || !Variables::Misc::PixelSurfRecode || !pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
			return false;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		const unsigned actor = static_cast<unsigned>(EntitySystem::GetEntityIndex(pPawn));
		if (!mori::movement::pixelsurf::republish(pCommand, pPawn, MovementOf(pPawn), actor, pCommand->CommandNumber))
			return false;

		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}

	void DrawMoriPixelSurf()
	{
		namespace ps = mori::movement::pixelsurf;
		if (!Variables::Misc::PixelSurfRecode || !MoriPs::HitPoint)
			return;

		const ps::Status status = ps::diagnostics();
		const double age = GetTickCount64() * .001 - status.published_at;
		const ps::Marker& marker = status.marker;
		if (!status.edge_found || !marker.valid || age < 0 || age > .25)
			return;

		const int* c = MoriPs::HitPointColor;
		const Colors accent(c[0], c[1], c[2], c[3]);
		Vector2D a, b;
		if (Math::WorldToScreen(Vector3D(marker.a.x, marker.a.y, marker.a.z), a) && Math::WorldToScreen(Vector3D(marker.b.x, marker.b.y, marker.b.z), b))
			RenderStackSystem::Line::Draw(a, b, accent, 1.5f);
		if (!marker.arrival)
			return;

		std::array<Vector2D, 64> points;
		for (int i = 0; i < 64; ++i)
		{
			const float angle = 2.f * 3.14159265358979323846f * i / 64;
			if (!Math::WorldToScreen(Vector3D(marker.landing.x + 4.f * std::cos(angle), marker.landing.y + 4.f * std::sin(angle), marker.landing.z), points[i]))
				return;
		}
		float area = 0.f;
		for (int i = 0; i < 64; ++i)
			area += points[i].x * points[(i + 1) % 64].y - points[(i + 1) % 64].x * points[i].y;
		if (!std::isfinite(area) || std::fabs(area) < 1.f)
			return;
		for (int i = 0; i < 64; ++i)
			RenderStackSystem::Line::Draw(points[i], points[(i + 1) % 64], accent, 1.75f);
	}
}
