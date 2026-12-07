#pragma once
#include "texturebug_host.h"
#include "head_wallbug.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace movement::texturebug
{
struct AirResponse
{
    bool valid{},ducking{};
    float maxspeed{},server_maxspeed{},weapon_maxspeed{},stamina{},duck{},friction{},wishspeed{},wishcap{},acceleration{};
    bool operator==(const AirResponse&) const=default;
};
inline AirResponse air_response(float maxspeed,float airaccelerate,float airmaxwish,float friction,float stamina,float duck,bool ducking,
    float server_maxspeed=260.f,float weapon_maxspeed=260.f)
{
    AirResponse result;
    for(float value:{maxspeed,server_maxspeed,weapon_maxspeed,airaccelerate,airmaxwish,friction,stamina,duck})if(!std::isfinite(value))return result;
    if(maxspeed<=0||server_maxspeed<=0||weapon_maxspeed<=0||airaccelerate<0||airmaxwish<0||friction<0||duck<0||duck>1)return result;
    result.maxspeed=maxspeed;result.stamina=stamina;result.duck=duck;result.friction=friction;result.ducking=ducking;
    result.server_maxspeed=server_maxspeed;result.weapon_maxspeed=weapon_maxspeed;
    const float recovery=std::clamp(1.f-stamina/100.f,0.f,1.f);
    result.wishspeed=(std::min)({maxspeed,server_maxspeed,weapon_maxspeed,260.f})*recovery*recovery;
    if(ducking)result.wishspeed*=1.f-.66f*duck;
    result.wishcap=(std::min)(airmaxwish,result.wishspeed);
    result.acceleration=result.wishspeed*airaccelerate*friction/64.f;
    result.valid=std::isfinite(result.acceleration);return result;
}
// Exact input/policy identity, never a rounded acceleration/outcome bucket.
using CandidateKey = std::array<std::uint32_t, 8>;
inline std::uint32_t float_key(float v) { return std::bit_cast<std::uint32_t>(v == 0.f ? 0.f : v); }
struct Score
{
    int quality{}; // 0 rejected, 1 measured approach, 2 catch, 3 observed continuation
    int held_ticks{}; // completed continuation, never inferred/unrun ticks
    double worst = std::numeric_limits<double>::infinity(), terminal{};
    int catch_tick{};
    CandidateKey key{};
    bool observe(float x, float y, float tx, float ty,
                 const std::array<shared::physics::Coder_t, 3> &coders)
    {
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        const float qx = shared::physics::Quantize(&coders[0], x), qy = shared::physics::Quantize(&coders[1], y);
        terminal = double(qx) * tx + double(qy) * ty;
        if (!std::isfinite(terminal)) return false;
        worst = (std::min)(worst, terminal);
        return true;
    }
};
inline bool better(const Score &a, const Score &b)
{
    if (!a.quality || !std::isfinite(a.worst) || !std::isfinite(a.terminal)) return false;
    if (!b.quality || !std::isfinite(b.worst) || !std::isfinite(b.terminal)) return true;
    if (a.quality != b.quality) return a.quality > b.quality;
    if (a.held_ticks != b.held_ticks) return a.held_ticks > b.held_ticks;
    if (a.worst != b.worst) return a.worst > b.worst;
    if (a.terminal != b.terminal) return a.terminal > b.terminal;
    if (a.catch_tick != b.catch_tick) return a.catch_tick < b.catch_tick;
    return a.key < b.key;
}
// One representable coordinate step toward the wall, including powers of two,
// negative positions, zero and subnormals. Double retains subnormal differences.
inline double normal_spacing(float x, float y, float nx, float ny)
{
    auto step=[](float v,float n) {
        if (n == 0.f) return 0.;
        const float next=std::nextafter(v,n>0 ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity());
        return std::fabs(double(next)-double(v))*std::fabs(double(n));
    };
    return step(x,nx)+step(y,ny);
}
template<class Value, std::size_t Capacity> struct ExactCache
{
    struct Entry { CandidateKey key{}; Value value{}; };
    std::array<Entry, Capacity> entries{};
    std::size_t count{};
    const Value *find(const CandidateKey &key) const
    { for (std::size_t i=0;i<count;++i) if(entries[i].key==key) return &entries[i].value; return nullptr; }
    void add(const CandidateKey &key,const Value &value)
    { if(count<Capacity) entries[count++]={key,value}; }
};
struct VerticalContact
{
    // Ballistic reference, not a second native simulation or a predicted catch.
    double free_z{},saved_z{};
    float free_vz{},saved_vz{},hull_top{};
    double plane{};
    bool supported{},face{},upper{},lower{},trace_limited{},posture_changed{},rise_supported{};
};
struct HoldFailure
{
    bool valid{};
    int tick=-1;
    const char* reason="None";
    double gap{};
};
struct GeometryCheck
{
    double gap{},plane{};
    bool checked{},face{},band_clear{};
    VerticalContact band{};
};
struct DropGeometry { bool checked{};GeometryCheck root{},forecast{}; };
enum LimitCause : unsigned { limit_time=1,limit_trials=2,limit_steps=4,limit_traces=8,limit_fault=16 };
// botox 12-05 eve: was 96 / 384. The trial cap ended 5 of 25 rides before search ms ran out; search ms still bounds the CPU
inline constexpr int ROUTE_TRIAL_CAP=160,ROUTE_STEP_CAP=640;
struct LimitSnapshot
{
    unsigned causes{},first{};
    double milliseconds{},allowance{};
    int trials{},steps{};
};
struct AnchorWork
{
    bool reset{},preventive{},improved{},stabilized{};
    int failed{},unheld{},unstable{},slower{}; // why drift candidates lost
    bool rescue{}; // gap at 7/256+: tangent speed may drop within TravelSafe
    double tolerance{};
};
struct StationaryWork
{
    bool braking{},predicted_stopped{},confirmed{},improved{};
    int trials{};
    double speed{},forecast_speed{},first_speed{};
    double gap_target{},forecast_gap_error{};
    double path_travel{};
};
struct DecisionWork
{
    struct RiseWork {
        bool requested{},proposed{},selected{};
        double allowance{};
        const char* reason="Rise acquisition not searched";
    } rise;
    stuck::head_wallbug::Work head_wallbug;
    unsigned root_flags{};
    bool jump_held{},jump_press{};
    struct TravelWork {
        int rejected_catch{};
    } travel;
    StationaryWork stationary;
    AnchorWork anchor;
    std::array<shared::physics::Coder_t,3> coders{};
    int evaluated{},cached{},compared{},continuations{};
    bool encoded{},truncated{};
    Score selected{};
    const char *phase="Entry",*rejected="None";
    std::array<float,3> origin{},velocity{};
    std::array<float,2> normal{};
    double gap{},hold_gap{},plan_gap{};
    float when{},yaw{};
    std::array<unsigned,8> rejects{}; // invalid, ground/type, stall, contact, progress, hold, budget, repeat
    bool root_valid{},expected_valid{},contact{},holding{},retained_hold{};
    bool current_catch{};
    bool warm_valid{},hold_lost{};
    bool extension_blocked{};
    int repair_attempts{};
    int proof_bursts{};
    int cut_trials{};
    bool cut_selected{};
    DropGeometry drop_geometry{};
    LimitSnapshot search_limit{},seed_limit{};
    HoldFailure first_hold_failure{};
    bool upper_acquired{},lower_acquired{},below_acquired{};
};
// Installed for one synchronous Texturebug invocation by its adapter.
DecisionWork &decision();
}

namespace movement::texturebug
{
// Published command observation, never a trial or the later camera direction.
struct HitInput
{
    unsigned command{};
    float yaw{},forward{},left{};
    bool valid{},phased{};
};
inline HitInput hit_input(unsigned command,const YawTape& tape)
{
    HitInput out;out.command=command;
    out.valid=command&&tape.present&&tape.has_view&&tape.finite&&tape.ordered&&!tape.truncated;
    if(!out.valid)return out;
    out.yaw=float(std::remainder(double(tape.opening_sum),360.));out.forward=tape.forward;out.left=tape.left;
    for(int i=0;i<tape.count;++i)if(tape.steps[i].when>0&&tape.steps[i].when<1&&
        (tape.steps[i].yaw!=0||tape.steps[i].forward!=0||tape.steps[i].left!=0||
         (tape.steps[i].button&0x618)))out.phased=true;
    return out;
}
inline std::string hit_message(const HitInput& input)
{
    char text[192];
    std::snprintf(text,sizeof(text),"tb with yaw %.4f | move %.4f / %.4f%s",input.yaw,input.forward,input.left,
        input.phased?" (opening input; subtick phases)":"");
    return text;
}
}

// The settings the core reads and the host reads it makes.
namespace movement::texturebug
{
using namespace source_move;
enum Type { route_search=2 };
inline void RecordPublished(const char *phase)
{
    auto &d=decision();d.phase=phase;d.expected_valid=true;
}
namespace Settings
{
namespace Misc
{
inline bool TextureBugSilent=true,TextureBugChatLog=false;
inline float TextureBugSearchMs=7.9f;
inline bool TextureBugAirStuck=false,TextureBugAutoCrouch=true;
}
namespace Debug {inline bool TextureBugLog=false;}
}
struct PlayerAccess
{
    C_CSPlayerPawn *GetLocalPlayerPawn(){return static_cast<C_CSPlayerPawn *>(host().pawn);}
    CCSPlayerController *GetLocalPlayerController(){return host().controller;}
    bool IsLocalPlayerAlive(){return host().enabled&&!host().fault;}
};
inline PlayerAccess *Players(){static PlayerAccess p;return &p;}
bool CurrentHull(C_CSPlayerPawn*,HostMove::Hull_t&);
AirResponse ReadAirResponse(const prediction::State&);
float JumpError();
std::optional<int> JumpTick();
void NotifyHit(const char *);
}

namespace movement::texturebug
{
using namespace source_move;








// Texture bug. Falling along a wall the hull catches on a seam of the wall faces when it crosses it
// a hair away from the face: the fall stops for a tick. The wall comes from 16 probes at the middle of the hull ( 37 units ,
// a gap of 4 at most ) or the lock , its plane from a sweep of the hull at it ( gap = how far the hull moves to it , plus
// 1/32 ). The input of a command is one side key and a yaw that change the speed into the wall by a wanted amount
// ( the push into or out of the wall turned toward the tangent until air acceleration gives just that ). Every
// try is engine prediction of this one command ( RunCommand ) and its end is free , catch ( the fall stopped in the air ) ,
// touch ( the face pushed the hull back ) or landed. In the hover band ( gap under 1/32 + 1/256 over the float spacing ) a
// sweep of up to 64 approaches finds where a hull trace ends on a flat top ( the seam ) and bisects the approach with tries ;
// after a hit the gap is held inside it ( re-catch ) ; farther out the hull creeps in by 1/100 of the gap , else it moves to
// the hover target in up to 4 tries. The reworked decision layer compares encoded native velocity and continuation;
// without a validated plan it yields the player's command. The command writer is WriteMove
class TextureBug final
{
public:
	auto OnCreateMove( CUserCmd* pUserCmd ) -> void;
    void SolveCommand(CUserCmd*,bool stance_search=false,bool reverse_brake=false); // shared solver; no feature activation
	auto Reset() -> void;
    void CopySolverState(const TextureBug&); // current solver state only
    bool ReplayCurrent(CUserCmd*); // selected command only; never searches or predicts

	auto IsActiveThisTick() const -> bool { return m_bActiveThisTick; }
	auto IsHitThisTick() const -> bool { return m_bHitThisTick; }

private:
	// A yaw and a side key ( -1 .. 1 , + left ) , forward is always 0
	struct Input_t
	{
		float m_flYaw = 0.0f;
		float m_flKey = 0.0f;
		bool m_bOriginal = false;
		bool m_bStand = false;
		float m_flPhaseWhen = -1.0f, m_flPhaseYaw = 0.0f;
		bool m_bCrouch = false;
		bool m_bCut = false;
	};
	static auto InputKey(const Input_t &input) -> CandidateKey;
	static auto SetPhases(MoveWrite_t &move,const Input_t &input) -> void;
	static auto SetStance(MoveWrite_t &move,const Input_t &input) -> void;
	static auto SameHull(const HostMove::Hull_t&,const HostMove::Hull_t&) -> bool;

	// How one tick of an input ended
	enum Class_t : uint8_t
	{
		CLASS_INVALID = 0 ,
		CLASS_FREE = 1 ,
		CLASS_CATCH = 2 ,
		CLASS_TOUCH = 3 ,
		CLASS_LANDED = 4 ,
	};

	// The pawn after one tick
	struct Trial_t
	{
		bool m_bValid = false;
		Vector3 m_vecOrigin{};
		Vector3 m_vecVelocity{};
		bool m_bOnGround = false;
		float m_flDuck{};
		float m_flHullHeight{};
		HostMove::Hull_t m_Hull{};
		bool m_bHullValid{};
		AirResponse m_AirResponse;
		bool m_bHullMeasured = false;
	};

	struct Wall_t
	{
		bool m_bFound = false;
		float m_flNormal[2] = {};
		float m_flPlane = 0.0f; // n . origin of the hull touching it
	};

	// A sample of the seam sweep
	struct SweepSample_t
	{
		double m_flApproach = 0.0; // u/s into the wall wanted
		double m_flDistance = 0.0; // the hull moved toward the wall this tick
		uint8_t m_nClass = 0; // 0 free , 1 touch , 2 catch ( a flat top ) , 3 slanted
	};

	struct Context_t
	{
		CUserCmd* m_pCmd = nullptr;
		CCSPlayerController* m_pController = nullptr;
		C_CSPlayerPawn* m_pPawn = nullptr;
		MoveBase_t m_Base{};
		float m_flCameraYaw = 0.0f;
		float m_flOpeningForward = 0.0f;
		float m_flOpeningLeft = 0.0f;

		Vector3 m_vecOrigin{};
		Vector3 m_vecVelocity{};
		HostMove::Hull_t m_Hull{};
		float m_flSlope = 0.7f;
		float m_flGravity = 800.0f;
		float m_flWishCap = 30.0f; // min( sv_air_max_wishspeed , max speed )
		float m_flAccel = 0.0f; // air acceleration of a tick ( half of it )
		float m_flHalfGravity = 6.25f; // gravity * 0.5 / 64
		float m_flFallFloor = 8.125f; // 1.3 * that: a fall slower than it has stopped
		float m_flMidHeight = 36.0f;
		float m_flReach = 37.0f;

		// The wall
		float m_flNormal[2] = {};
		double m_flPlane = 0.0;
		double m_flGap = 0.0;
		float m_flTangent[2] = {};
		float m_flPerp[2] = {};
		float m_flAlongSigned = 0.0f;
		float m_flReferenceYaw = 0.0f;
		Input_t m_Default{};
		float m_flFallVz = 0.0f; // vz after half a tick of gravity
		float m_flInto = 0.0f; // speed into the wall
		double m_flSpacing = 0.0; // float spacing of the origin along the normal
		double m_flHover = 0.0; // hover target gap
		bool m_bFalling = false;
		bool m_bRouteSeed = false;
        bool m_bStationary = false;
		bool m_bAutoCrouch = false;
		bool m_bStanceSearch = false; // active Wallsurf Advanced only
        bool m_bReverseBrake = false;
		AirResponse m_AirResponse;
		std::optional<double> m_BrakeGap;
		std::optional<double> m_BrakeInto;
		bool m_bRiseAssisted=false;
		stuck::RiseProposal m_RiseProposal;

		// Time budget , runs , the plan
		HostMove::Timer_t m_Timer{};
		bool m_bTimeOut = false;
		int m_nSims = 0;
		int m_nTrials = 0;
		ExactCache<Trial_t,48> m_Cache;
		bool m_bHave = false;
		bool m_bCatch = false;
		Input_t m_Plan{};
		double m_flPlanGap = 0.0;
	};

	// Geometry
	auto ProbeWall( const Context_t& Ctx , const Vector3& vecOrigin , const float Dir[2] , float flHeight , float flReach , float flBoxHeight = 0.125f ) -> Wall_t;
	auto HullPlane( const Context_t& Ctx , const Vector3& vecOrigin , const float Normal[2] , double flEstimate , double& flPlane , const HostMove::Hull_t* hull=nullptr ) -> bool;
	auto GroundBelow( const Context_t& Ctx , const Vector3& vecPosition , const float Offset[2] , float flReach ) -> bool;
	auto WallAbove( const Context_t& Ctx , const Vector3& vecPosition , const float Normal[2] , double flPlane ) -> bool;

	// Input
	auto ApproachInput( const Context_t& Ctx , double flApproach ) const -> Input_t;
	auto AirAccel( const Context_t& Ctx , const Input_t& Input , float& flX , float& flY ) const -> void;

	// One tick of RunCommand
	auto WriteInput( Context_t& Ctx , const Input_t& Input ) -> void;
	auto PublishInput(Context_t&,const Input_t&) -> void;
	auto RunTrial( Context_t& Ctx , const Input_t& Input ) -> Trial_t;
	auto Classify( const Context_t& Ctx , const Trial_t& Trial , const Input_t& Input ) -> uint8_t;
	auto EndGap( const Context_t& Ctx , const Trial_t& Trial ) const -> double;
	auto Try( Context_t& Ctx , double flApproach , Input_t& Input , Trial_t& Trial ) -> uint8_t;
	auto TimeLeft( Context_t& Ctx ) -> bool;

	auto Plan( Context_t& Ctx ) -> void;
	auto SeamSweep( Context_t& Ctx ) -> void;
	static constexpr int ROUTE_HORIZON=4,ROUTE_WIDTH=3;
	struct Route_t
	{
		std::array<Input_t,ROUTE_HORIZON> inputs{};
		std::array<Trial_t,ROUTE_HORIZON> states{};
		std::array<VerticalContact,ROUTE_HORIZON> vertical{};
		int count{},catch_tick=-1;
		Score score{};
		HoldFailure failure{};
        bool rise_assisted=false;
        int rise_jump_tick{};
    };
    auto TravelStep(const Context_t&,const Vector3&,const Trial_t&,int tick=0) const -> bool;
    auto TravelSafe(const Context_t&,const Route_t&) const -> bool;
    auto TravelReplacement(const Context_t&,const Route_t&,const Route_t&) const -> bool;
    auto RouteCandidates(const Context_t&,const Input_t&,std::array<Input_t,40>&,bool include_stances=true) const -> int;
    auto CrouchPreview(Context_t&,Trial_t&) -> bool;
    auto CutInput(const Context_t&,int cut,double depth,Input_t&) const -> bool;
    auto HoldCandidates(const Context_t&,const Input_t&,std::array<Input_t,20>&) const -> int;
    auto HoldCandidates(const Context_t&,const Input_t&,std::array<Input_t,16>&) const -> int;
	static auto FutureOriginal(Context_t&,const Context_t&) -> bool;
	auto RecoveryCandidates(const Context_t&,std::array<Input_t,16>&) const -> int;
	auto UpperWall(const Context_t&,const Vector3&,const float[2],float) -> Wall_t;
	auto LowerWall(const Context_t&,const Vector3&,const float[2],float) -> Wall_t;
	auto BelowWall(const Context_t&,const Vector3&,const float[2],float) -> Wall_t;
	static auto BelowDrop(const Context_t&) -> float;
	auto UpperContact(const Context_t&,const Vector3&,const float[2],double,VerticalContact&) -> bool;
	auto CheckGeometry(const Context_t&,const Vector3&,GeometryCheck&) -> void;
	auto RecordLimit(const Context_t&,unsigned) -> void;
    auto RouteTrial(Context_t&,Route_t&,int suffix_mode=0,float brake_push=0,float brake_strength=1.f) -> bool;
    auto BrakeInput(const Context_t&,float push,float strength=1.f) const -> Input_t;
    auto RouteBrake(Context_t&,Route_t&) -> void;
	auto RouteRise(Context_t&,Route_t&) -> bool;
	auto ObserveHold(Context_t&) -> void;
	auto RouteSearch(Context_t&) -> void;
	auto WitnessPublished() -> bool;
	auto UpdateAnchor(Context_t&,bool holding,bool consecutive) -> void;
	auto PreventDrift(Context_t&,Route_t&) -> void;
	struct GapAnchor_t {
		bool valid{};
		double gap{},plane{};
		std::array<float,2> normal{};
	};
	GapAnchor_t m_GapAnchor{};
	GapAnchor_t m_LostAnchor{};unsigned m_LostAnchorCommand{}; // a one-cmd blip must not re-anchor at the crept gap
	Route_t m_Route{};
	unsigned m_RouteCommand{};
	int m_RouteLiveHeld{};
    int m_StationaryTicks{};
    std::optional<Vector3> m_StationaryOrigin;
	std::optional<unsigned> m_ObservedCommand;

	auto Unlock() -> void;
	auto Notify( const char* szWhat ) -> void;

private:
	bool m_bActiveThisTick = false;
	bool m_bStanceSearch = false;
    bool m_bReverseBrake = false;
	bool m_bHitThisTick = false;
	std::optional<uint32_t> m_nCommand;

	// Active , locked , the wall ( normal , plane , tangent sign ) , the input , the command yaw , the planned command , its
	// end gap , a catch planned , the fall speed of the last command , hits
	bool m_bActive = false;
	bool m_bLocked = false;
	float m_flNormal[2] = {};
	double m_flPlane = 0.0;
	float m_flTangentSign = 0.0f;
	Input_t m_Input{};
    HitInput m_HitInput{};
	// Target used by the measured continuation controller, revalidated from
	// each fresh command start rather than replaced by another entry sweep.
	std::optional<double> m_HoldGap;
	float m_flCameraYaw = 0.0f;
	std::optional<uint32_t> m_nPlannedCommand;
	double m_flPlannedGap = 0.0;
	bool m_bPlannedCatch = false;
	float m_flLastVelocityZ = 0.0f;
	int m_nHits = 0;

	// The writes of the other frames of a command
	float m_flOpeningForward = 0.0f;
	float m_flOpeningLeft = 0.0f;
	MoveBase_t m_FrameBase{};
};

auto GetTextureBug() -> TextureBug*;

}
