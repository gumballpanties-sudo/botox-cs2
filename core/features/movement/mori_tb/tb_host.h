#pragma once
// Mori's source_movement host (adapter.h / common.h) on botox: the names the copied Texturebug core is written against.
#include "../../../../valve/structs/c_user_cmd.h"
#include "subtick.h"
#include "command.h"
#include "options.h"
#include "../mori_shared/native.h"
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#undef min
#undef max

namespace mori::movement
{
struct Vector3
{
    float m_x{},m_y{},m_z{};
    Vector3()=default;
    Vector3(float x,float y,float z):m_x(x),m_y(y),m_z(z){}
};
// Mori's trace result names; filled from botox's CGameTrace by SolaceMove::Trace.
struct CGameTrace
{
    Vector3 vecEnd{},vecNormal{};
    float flFraction=1.f;
    bool bStartSolid{};
};
void DevLog(const char* format,...);
}
#define DEV_LOG(...) ::mori::movement::DevLog(__VA_ARGS__)

namespace mori::prediction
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


#include "rise_acquisition.h"

namespace mori::movement::source_move
{
namespace SolaceMove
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
    mori::prediction::State root{},predicted{};
    std::vector<CUserCmd*> before; // botox: commands the game has not predicted yet, replayed ahead of every trial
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
    static constexpr float TickInterval=1.f/64.f;
    float AirAccelerate()const{return host().airaccelerate;}
    float AirMaxWishSpeed()const{return host().airmaxwish;}
    float StandableNormal()const{return host().standable;}
    float Gravity()const{return host().gravity;}
    bool SubtickViewAngles()const{return host().subtick;}
};
CL_MoveVars *GetCL_MoveVars();
struct CommandNumber {unsigned GetNumber()const{return host().sequence;}};
CommandNumber *GetCL_Command();

// botox CUserCmd reads for the lines Mori wrote against the protobuf API
float CmdViewYaw(const CUserCmd*,float fallback);
std::uint64_t CmdButtons(const CUserCmd*);
}
