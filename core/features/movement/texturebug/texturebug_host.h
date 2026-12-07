#pragma once
#include "../../../../valve/structs/c_user_cmd.h"
#include "../shared/physics/native.h"
#include "rise_acquisition.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>
#undef min
#undef max

class CUserCmd;
class CBaseUserCmdPB;
namespace movement::source_move
{
// Full copy of a CSubtickMoveStep , absent fields stay absent when written back
struct SubtickStepData_t
{
	std::optional<uint64_t> m_nButton;
	std::optional<bool> m_bPressed;
	std::optional<float> m_flWhen;
	std::optional<float> m_flForwardDelta;
	std::optional<float> m_flLeftDelta;
	std::optional<float> m_flPitchDelta;
	std::optional<float> m_flYawDelta;

	inline auto GetButton() const -> uint64_t { return m_nButton.value_or( 0 ); }
	inline auto GetWhen() const -> float { return m_flWhen.value_or( 0.f ); }

	auto operator==( const SubtickStepData_t& ) const -> bool = default;
};

// Reads and rewrites the command subtick_moves through the raw repeated field
class CL_SubtickMove final
{
public:
	auto Read( CUserCmd* pUserCmd ) -> std::vector<SubtickStepData_t>;
	auto ReadFrom( const CBaseUserCmdPB* pBase ) -> std::vector<SubtickStepData_t>;
	// Replaces the whole list in the given order: grows with blank steps , frees the extra ones like RemoveLast
	auto Write( CUserCmd* pUserCmd , const std::vector<SubtickStepData_t>& Steps ) -> bool;
};

auto GetCL_SubtickMove() -> CL_SubtickMove*;

}

namespace movement::source_move
{
// A strafe inside the command ( acceleration in a detect ) the way the auto strafe turns: the keys stay those of the move ,
// the movement yaw of every phase ( from its when to the next one , the last to the end of the command ) goes into subtick
// yaw deltas. Gravity runs once a tick and the move at every subtick step , so the detect yaw can hold the first part of
// the tick and the phases gain speed in the rest of it. Needs sv_subtick_movement_view_angles. No strafe without phases
struct MoveStrafe_t
{
	struct Key_t
	{
		float m_flWhen = 0.0f;
		float m_flYaw = 0.0f;
	};

	static constexpr int MAX_KEYS = 24;
	Key_t m_Keys[MAX_KEYS] = {};
	int m_nKeys = 0;

	auto IsActive() const -> bool { return m_nKeys > 0; }
	// Phases go in when order: one not after the last , out of [ 0 , 1 ) or past the cap is dropped
	auto Add( float flWhen , float flYaw ) -> bool
	{
		if ( m_nKeys >= MAX_KEYS || !( flWhen >= 0.0f && flWhen < 1.0f ) || ( m_nKeys > 0 && !( flWhen > m_Keys[m_nKeys - 1].m_flWhen ) ) )
			return false;

		m_Keys[m_nKeys++] = { flWhen , flYaw };
		return true;
	}
};

// The command writer of the movement features ( texture bug , pixel surf ) with perfect silent.
// Move keys: the buttons of every subtick step lose the move bits and all their deltas , one step without a button at
// when 0 first carries the analog change from the last command , the held / changed / scroll button states follow the keys.
// Perfect silent ( sv_subtick_movement_view_angles ): the command view keeps the camera yaw , the first step carries the yaw
// change as its yaw delta and a blank step closes the command at when 1 , so the movement turns and the camera does not
struct MoveWrite_t
{
	float m_flCameraYaw = 0.0f; // the view of the command as the player made it ( this call )
	float m_flYaw = 0.0f; // the yaw the movement uses
	float m_flForward = 0.0f;
	float m_flLeft = 0.0f;
	float m_flOpeningForward = 0.0f; // the move the last command ended with
	float m_flOpeningLeft = 0.0f;
	bool m_bSilent = true;
	// A silent command without keys keeps the camera yaw as it is
	bool m_bIdleCamera = true;
	// The keys the write owns: cleared from the steps , held from the move , their flips reported , no scroll of them
	uint64_t m_nOwnedKeys = 0x618; // IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT
	uint64_t m_nHeldKeys = 0;
	// The movement turns to every phase of the strafe ( blank steps bound them , the view of the command stays )
	MoveStrafe_t m_Strafe{};
};

// The command as the player made it: every write starts from it
struct MoveBase_t
{
	std::vector<SubtickStepData_t> m_Steps;
	uint64_t m_nButtons[3] = {};

	// What a write changes besides the steps and buttons , put back by RestoreMove
	bool m_bButtonsPb = false;
	uint64_t m_nButtonsPb[3] = {};
	std::optional<float> m_flForward;
	std::optional<float> m_flLeft;
	std::optional<int32_t> m_nMouseDx;
	std::optional<int32_t> m_nMouseDy;
	bool m_bViewAngles = false;
	float m_flViewAngles[3] = {};
};

auto CaptureMove( CUserCmd* pUserCmd ) -> MoveBase_t;
// True when the yaw went through perfect silent
auto WriteMove( CUserCmd* pUserCmd , const MoveBase_t& Base , const MoveWrite_t& Move ) -> bool;
// The command back as it was captured
auto RestoreMove( CUserCmd* pUserCmd , const MoveBase_t& Base ) -> void;

}

namespace movement::source_move
{
struct Config
{
    bool silent=false;
};
struct Diagnostics
{
    const char *reason="Idle";
    bool fault{};
    int traces{},steps{};
    double milliseconds{};
};
}

namespace movement
{
struct Vector3
{
    float m_x{},m_y{},m_z{};
    Vector3()=default;
    Vector3(float x,float y,float z):m_x(x),m_y(y),m_z(z){}
};
// Trace result; filled from the game's CGameTrace by HostMove::Trace.
struct CGameTrace
{
    Vector3 vecNormal{};
    float flFraction=1.f;
    bool bStartSolid{};
};
void DevLog(const char* format,...);
}
#define DEV_LOG(...) ::movement::DevLog(__VA_ARGS__)

namespace movement::prediction
{
struct State
{
    float origin[3]{}, velocity[3]{}, networked_velocity[3]{}, networked_origin[3]{};
    float last_movement_impulses[3]{}, surface_friction{};
    std::uint32_t flags{}, ground{};
    float stamina{}, duck{};
    int tick{};
    std::uint8_t move_type{},actual_move_type{};
};
inline constexpr unsigned max_trial_ticks=128;
}


namespace movement::source_move
{
namespace HostMove
{
	auto BeginCommand( uint32_t nCommand ) -> void;
	auto TakeTrace( int nCount = 1 ) -> bool;
	auto TracesLeft() -> int;

	struct Hull_t
	{
		Vector3 m_vecMins{ -16.0f , -16.0f , 0.0f };
		Vector3 m_vecMaxs{ 16.0f , 16.0f , 72.0f };
		float m_flExtX = 16.0f;
		float m_flExtY = 16.0f;
	};
	auto ReadHull( C_CSPlayerPawn* pPawn ) -> Hull_t;

	inline const Vector3 PROBE_MINS{ -0.125f , -0.125f , 0.0f };
	inline const Vector3 PROBE_MAXS{ 0.125f , 0.125f , 0.125f };

	auto Trace( const Vector3& vecStart , const Vector3& vecEnd , const Vector3& vecMins , const Vector3& vecMaxs , CGameTrace& Trace ) -> void;
	auto IsHit( const CGameTrace& Trace ) -> bool;
	auto Sane( float flValue , float flDefault ) -> float;
	auto StandableNormal() -> float;
	auto Gravity( C_CSPlayerPawn* pPawn ) -> float;
	auto NormalizeYaw( float flYaw ) -> float;
	inline auto Sign( float flValue ) -> float { return flValue >= 0.0f ? 1.0f : -1.0f; }

	class Timer_t
	{
	public:
		Timer_t():m_Start(std::chrono::steady_clock::now()){}
		auto Ms() const -> double {return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-m_Start).count();}
	private:
		std::chrono::steady_clock::time_point m_Start;
	};
}

struct Host
{
    CUserCmd *command{};void *pawn{},*movement{};CCSPlayerController *controller{};
    unsigned actor{},sequence{};bool enabled{},operation_failed{},simulating{};
    bool fault{},subtick=true;
    float camera_yaw{};
    float maxspeed=250,friction=1,airaccelerate=12,airmaxwish=30,standable=.7f,gravity=800;
    float gravity_scale=1;
    unsigned char move_type=2;
    Vector3 mins{-16,-16,0},maxs{16,16,72};
    movement::prediction::State root{},predicted{};
    std::vector<CUserCmd*> before; // commands the game has not predicted yet, replayed ahead of every trial
    Config config;
    Diagnostics sample;
};
Host &host();
bool reference(CUserCmd *,void *pawn,void *movement,void *controller,unsigned actor,unsigned sequence,
               bool silent,const std::function<bool()> &,Diagnostics &);
struct MovementServices
{
    float m_flMaxspeed()const{return host().maxspeed;}
    float m_flSurfaceFriction()const{return host().friction;}
};
MovementServices *PawnMovement(C_CSPlayerPawn *);
Vector3 PawnOrigin(C_CSPlayerPawn *);
Vector3 PawnVelocity(C_CSPlayerPawn *);
unsigned PawnFlags(C_CSPlayerPawn *);
unsigned char PawnMoveType(C_CSPlayerPawn *);
inline float CameraYaw(){return host().camera_yaw;}
class CL_Prediction
{
public:
    bool Simulate(CCSPlayerController *,C_CSPlayerPawn *,CUserCmd *,int,const std::function<bool(int)> &,const std::function<bool(int)> &,bool candidate_rejection=false);
    bool Repredict(CCSPlayerController *,C_CSPlayerPawn *,CUserCmd *);
    bool IsValid()const{return host().enabled&&!host().operation_failed;}
    bool IsEnginePredicted()const{return IsValid();}
    unsigned GetPreFlags()const{return host().root.flags;}
    unsigned char GetPreActualMoveType()const{return host().move_type;}
    Vector3 GetStartOrigin()const;
    Vector3 GetStartVelocity()const;
    bool GetPreHull(Vector3 &a,Vector3 &b)const{a=host().mins;b=host().maxs;return IsValid();}
    bool GetPreCmdMove(C_CSPlayerPawn *p,float &a,float &b)const{return ReadCmdMove(p,a,b);}
    static bool ReadCmdMove(C_CSPlayerPawn *,float &,float &);
};
CL_Prediction *GetCL_Prediction();
struct CL_MoveVars
{
    float AirAccelerate()const{return host().airaccelerate;}
    float AirMaxWishSpeed()const{return host().airmaxwish;}
    float StandableNormal()const{return host().standable;}
    bool SubtickViewAngles()const{return host().subtick;}
};
CL_MoveVars *GetCL_MoveVars();
struct CommandNumber {unsigned GetNumber()const{return host().sequence;}};
CommandNumber *GetCL_Command();

// CUserCmd reads on the raw structs
float CmdViewYaw(const CUserCmd*,float fallback);
std::uint64_t CmdButtons(const CUserCmd*);
}

class CUserCmd;

namespace movement::texturebug
{
// A read-only serialized-command observation. The sums describe float tape
// arithmetic, not an independently observed engine movement heading.
struct YawTape
{
    struct Step {
        float when{},yaw{},pitch{},forward{},left{};
        std::uint64_t button{};
    };
    std::array<Step,64> steps{};
    int count{},total{};
    float view{},pitch{},forward{},left{},opening_sum{},end_sum{};
    bool present{},has_view{},finite=true,truncated{},ordered=true;
};
// Body on the CUserCmd raw structs (texturebug_host.cpp).
YawTape capture_yaw(const CUserCmd* cmd);
}

namespace movement::texturebug
{
// Reuse the first frame's movement tape, but never replay old shooting/use
// events or button words over fresh player input on later command rebuilds.
inline void refresh_unowned(source_move::MoveBase_t &base,const source_move::MoveBase_t &now)
{
    constexpr std::uint64_t owned=0x618|4; // directional movement and duck
    for(int i=0;i<3;++i) {
        base.m_nButtons[i]=(base.m_nButtons[i]&owned)|(now.m_nButtons[i]&~owned);
        base.m_nButtonsPb[i]=(base.m_nButtonsPb[i]&owned)|(now.m_nButtonsPb[i]&~owned);
        base.m_flViewAngles[i]=now.m_flViewAngles[i];
    }
    base.m_bViewAngles=now.m_bViewAngles;base.m_bButtonsPb=now.m_bButtonsPb;
    base.m_nMouseDx=now.m_nMouseDx;base.m_nMouseDy=now.m_nMouseDy;
    for(auto &step:base.m_Steps) {
        if(step.GetButton()) {step.m_nButton=step.GetButton()&owned;if(!step.GetButton())step.m_bPressed=false;}
    }
    for(const auto &step:now.m_Steps) if(const auto unowned=step.GetButton()&~owned) {
        source_move::SubtickStepData_t event{};event.m_nButton=unowned;event.m_bPressed=step.m_bPressed;event.m_flWhen=step.m_flWhen;
        base.m_Steps.push_back(event);
    }
}
}
