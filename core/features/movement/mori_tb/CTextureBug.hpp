#pragma once

#include "tb_host.h"


#include "ranking.h"
#include "hit_input.h"





#include <cstdint>
#include <optional>
#include <vector>
namespace mori::movement::texturebug
{
using namespace source_move;








// Texture bug of the Solace CS2 cheat ( features::movement::texturebug::on_create_move 0x1801f97b0 ) written back from its
// disassembly , with its air stuck. Falling along a wall the hull catches on a seam of the wall faces when it crosses it
// a hair away from the face: the fall stops for a tick. The wall comes from 16 probes at the middle of the hull ( 37 units ,
// a gap of 4 at most ) or the lock , its plane from a sweep of the hull at it ( gap = how far the hull moves to it , plus
// 1/32 ). The input of a command is one side key and a yaw that change the speed into the wall by a wanted amount
// ( 0x180205ff0: the push into or out of the wall turned toward the tangent until air acceleration gives just that ). Every
// try is engine prediction of this one command ( RunCommand ) and its end is free , catch ( the fall stopped in the air ) ,
// touch ( the face pushed the hull back ) or landed. In the hover band ( gap under 1/32 + 1/256 over the float spacing ) a
// sweep of up to 64 approaches finds where a hull trace ends on a flat top ( the seam ) and bisects the approach with tries ;
// after a hit the gap is held inside it ( re-catch ) ; farther out the hull creeps in by 1/100 of the gap , else it moves to
// the hover target in up to 4 tries. The reworked decision layer compares encoded native velocity and continuation;
// without a validated plan it yields the player's command. Air stuck holds the hull at the
// wall with the smallest push that keeps the fall stopped. The command writer is CMoveWriter ( 0x1802034a0 )
class CTextureBug final
{
public:
	auto OnCreateMove( CUserCmd* pUserCmd ) -> void;
    void SolveCommand(CUserCmd*,bool texture_catches,bool stationary,bool stance_search=false,bool reverse_brake=false); // shared solver; no feature activation
	auto Reset() -> void;
    void CopySolverState(const CTextureBug&); // current solver state only; archived Luxe mutex is never copied
    bool ReplayCurrent(CUserCmd*); // selected command only; never searches or predicts

	auto IsActiveThisTick() const -> bool { return m_bActiveThisTick; }
	auto IsHitThisTick() const -> bool { return m_bHitThisTick; }
	auto OnRender() -> void;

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
	};
	static auto InputKey(const Input_t &input) -> CandidateKey;
	static auto SetPhases(MoveWrite_t &move,const Input_t &input) -> void;
	static auto SetStance(MoveWrite_t &move,const Input_t &input) -> void;
	static auto SameHull(const SolaceMove::Hull_t&,const SolaceMove::Hull_t&) -> bool;

	// 0x180207b50: how one tick of an input ended
	enum Class_t : uint8_t
	{
		CLASS_INVALID = 0 ,
		CLASS_FREE = 1 ,
		CLASS_CATCH = 2 ,
		CLASS_TOUCH = 3 ,
		CLASS_LANDED = 4 ,
	};

	// 0x180207a80: the pawn after one tick ( lambda 0x1804bf148 )
	struct Trial_t
	{
		bool m_bValid = false;
		Vector3 m_vecOrigin{};
		Vector3 m_vecVelocity{};
		bool m_bOnGround = false;
		float m_flDuck{};
		float m_flHullHeight{};
		SolaceMove::Hull_t m_Hull{};
		bool m_bHullValid{};
		AirResponse m_AirResponse;
		bool m_bHullMeasured = false;
	};

	// 0x180201bd0
	struct Wall_t
	{
		bool m_bFound = false;
		float m_flNormal[2] = {};
		float m_flPlane = 0.0f; // n . origin of the hull touching it
	};

	// A sample of the seam sweep ( 24 bytes at rsp + 0x?? in theirs )
	struct SweepSample_t
	{
		double m_flApproach = 0.0; // u/s into the wall wanted
		double m_flDistance = 0.0; // the hull moved toward the wall this tick
		uint8_t m_nClass = 0; // 0 free , 1 touch , 2 catch ( a flat top ) , 3 slanted
		float m_flHitZ = 0.0f;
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
		SolaceMove::Hull_t m_Hull{};
		float m_flSlope = 0.7f;
		float m_flGravity = 800.0f;
		float m_flWishCap = 30.0f; // min( sv_air_max_wishspeed , max speed )
		float m_flAccel = 0.0f; // air acceleration of a tick ( half of it , as theirs )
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
		bool m_bLumia = false,m_bLumiaSeed = false;
        bool m_bStationary = false;
		bool m_bAutoCrouch = false;
		bool m_bStanceSearch = false; // active Wallsurf Advanced only
        bool m_bReverseBrake = false;
		AirResponse m_AirResponse;
		std::optional<double> m_BrakeGap;
		std::optional<double> m_BrakeInto;
		bool m_bRiseAssisted=false;
		solace_port::RiseProposal m_RiseProposal;

		// Time budget , runs , the plan
		SolaceMove::Timer_t m_Timer{};
		bool m_bTimeOut = false;
		int m_nSims = 0;
		int m_nTrials = 0;
		ExactCache<Trial_t,48> m_Cache;
		bool m_bHave = false; // v848
		bool m_bCatch = false; // v847
		Input_t m_Plan{};
		double m_flPlanGap = 0.0;
		double m_flPlanApproach = 0.0;
	};

	// Geometry ( 0x180201bd0 / 0x180203810 / 0x180201ef0 / 0x1802022f0 )
	auto ProbeWall( const Context_t& Ctx , const Vector3& vecOrigin , const float Dir[2] , float flHeight , float flReach ) -> Wall_t;
	auto HullPlane( const Context_t& Ctx , const Vector3& vecOrigin , const float Normal[2] , double flEstimate , double& flPlane , const SolaceMove::Hull_t* hull=nullptr ) -> bool;
	auto GroundBelow( const Context_t& Ctx , const Vector3& vecPosition , const float Offset[2] , float flReach ) -> bool;
	auto WallAbove( const Context_t& Ctx , const Vector3& vecPosition , const float Normal[2] , double flPlane ) -> bool;

	// Input ( 0x180205ff0 / 0x1802065a0 )
	auto ApproachInput( const Context_t& Ctx , double flApproach ) const -> Input_t;
	auto AirAccel( const Context_t& Ctx , const Input_t& Input , float& flX , float& flY ) const -> void;

	// One tick of RunCommand ( 0x180207a80 / 0x180207b50 )
	auto WriteInput( Context_t& Ctx , const Input_t& Input ) -> void;
	auto PublishInput(Context_t&,const Input_t&) -> void;
	auto RunTrial( Context_t& Ctx , const Input_t& Input ) -> Trial_t;
	auto Classify( const Context_t& Ctx , const Trial_t& Trial , const Input_t& Input ) -> uint8_t;
	auto EndGap( const Context_t& Ctx , const Trial_t& Trial ) const -> double;
	auto Try( Context_t& Ctx , double flApproach , Input_t& Input , Trial_t& Trial ) -> uint8_t;
	auto TimeLeft( Context_t& Ctx ) -> bool;

	// Air stuck ( 0x180203d40 ) , the hover solver
	auto AirStuck( Context_t& Ctx , Input_t& Input ) -> bool;
	auto Plan( Context_t& Ctx ) -> void;
	auto Optimize( Context_t& Ctx ) -> void;
	auto SeamSweep( Context_t& Ctx ) -> void;
	static constexpr int LUMIA_HORIZON=4,LUMIA_WIDTH=3;
	struct LumiaPath_t
	{
		std::array<Input_t,LUMIA_HORIZON> inputs{};
		std::array<Trial_t,LUMIA_HORIZON> states{};
		std::array<VerticalContact,LUMIA_HORIZON> vertical{};
		int count{},catch_tick=-1;
		Score score{};
		HoldFailure failure{};
        bool rise_assisted=false;
        int rise_jump_tick{};
        const char* branch="Entry search";
    };
    auto LumiaTravelStep(const Context_t&,const Vector3&,const Trial_t&,int tick=0) const -> bool;
    auto LumiaTravelSafe(const Context_t&,const LumiaPath_t&) const -> bool;
    auto LumiaTravelReplacement(const Context_t&,const LumiaPath_t&,const LumiaPath_t&) const -> bool;
    auto LumiaRecordTravel(const Context_t&,const LumiaPath_t&) -> void;
    auto LumiaCandidates(const Context_t&,const Input_t&,std::array<Input_t,40>&,bool include_stances=true) const -> int;
    auto LumiaCrouchPreview(Context_t&,Trial_t&) -> bool;
    static auto LumiaSameHull(const SolaceMove::Hull_t&,const SolaceMove::Hull_t&) -> bool;
    auto LumiaHoldCandidates(const Context_t&,const Input_t&,std::array<Input_t,20>&) const -> int;
    auto LumiaHoldCandidates(const Context_t&,const Input_t&,std::array<Input_t,16>&) const -> int;
	static auto LumiaFutureOriginal(Context_t&,const Context_t&) -> bool;
	auto LumiaRecoveryCandidates(const Context_t&,std::array<Input_t,16>&) const -> int;
	auto LumiaUpperWall(const Context_t&,const Vector3&,const float[2],float) -> Wall_t;
	auto LumiaLowerWall(const Context_t&,const Vector3&,const float[2],float) -> Wall_t;
	auto LumiaUpperContact(const Context_t&,const Vector3&,const float[2],double,VerticalContact&,bool count=true) -> bool;
	auto LumiaGeometry(const Context_t&,const Vector3&,GeometryCheck&) -> void;
	auto LumiaLimit(const Context_t&,unsigned,int required=1) -> void;
    auto LumiaTrial(Context_t&,LumiaPath_t&,int suffix_mode=0,float brake_push=0,float brake_strength=1.f) -> bool;
    auto LumiaBrakeInput(const Context_t&,float push,float strength=1.f) const -> Input_t;
    auto LumiaBrake(Context_t&,LumiaPath_t&) -> void;
	auto LumiaRise(Context_t&,LumiaPath_t&) -> bool;
	auto LumiaObserve(Context_t&) -> void;
	auto LumiaSearch(Context_t&) -> void;
	auto LumiaWitness() -> bool;
	auto LumiaUpdateAnchor(Context_t&,bool holding,bool consecutive) -> void;
	auto LumiaPreventDrift(Context_t&,LumiaPath_t&) -> void;
	struct LumiaGapAnchor_t {
		bool valid{};
		double gap{},plane{};
		std::array<float,2> normal{};
	};
	LumiaGapAnchor_t m_LumiaAnchor{};
	LumiaPath_t m_LumiaRoute{};
	unsigned m_LumiaCommand{};
	int m_LumiaLiveHeld{};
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

	// byte_1808bea00: active ( +0 ) , locked ( +1 ) , the wall ( +8 normal , +0x10 plane , +0x18 tangent sign ) , the input
	// ( +0x1c yaw , +0x20 key ) , the command yaw ( +0x24 ) , the planned command ( +0x30 ) , its end gap ( +0x38 ) , a catch
	// planned ( +0x40 ) , the fall speed of the last command ( +0x64 ) , hits ( +0x108 )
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

	// +0x3319 .. +0x3330: air stuck held , its push and brake , ticks held , the height it holds at , hit counted
	bool m_bAirStuck = false;
	float m_flAirPush = 0.0f;
	float m_flAirBrake = 0.0f;
	int m_nAirTicks = 0;
	int m_nAirHeld = 0;
	float m_flAirZ = 0.0f;
	bool m_bAirHit = false;
	bool m_bAirNoPushLogged = false;

	// The writes of the other frames of a command
	float m_flOpeningForward = 0.0f;
	float m_flOpeningLeft = 0.0f;
	MoveBase_t m_FrameBase{};
};

auto GetTextureBug() -> CTextureBug*;

}
