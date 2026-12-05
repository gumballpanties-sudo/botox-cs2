#pragma once
// Mori texturebug/adapter.h: the settings the core reads and the host reads it makes (Luxe-only Collision / Bounds / Project dropped).
#include "ranking.h"
namespace mori::movement::texturebug
{
using namespace source_move;
enum Type { /* archived: solace=0, luxeware=1, */ lumia=2 };
inline void RecordPublished(const char *phase)
{
    auto &d=decision();d.phase=phase;d.expected_valid=true;
    std::copy_n(host().predicted.origin,3,d.expected_origin.begin());
    std::copy_n(host().predicted.velocity,3,d.expected_velocity.begin());
}
namespace Settings
{
namespace Misc
{
inline bool TextureBug=true,TextureBugSilent=true,TextureBugChatLog=false,AirStuck=false;
inline int TextureBugType=lumia,TextureBugMode{},TextureBugKey{},AirStuckMode{},AirStuckKey{};
inline bool LxTextureBugAdvanced=true,LxTextureBugNeedsKeys=false,LxTextureBugLongHold=true,LxTextureBugShowRoute=true;
inline float LxTextureBugSearchMs=7.9f,LxTextureBugGrabRange=128;
inline float LumiaTextureBugSearchMs=7.9f;
inline bool LumiaAirStuck=false,LumiaAutoCrouch=true;
inline int LxTextureBugHoldTicks=0,LxTextureBugHoldVariants=1;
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
bool CurrentHull(C_CSPlayerPawn*,SolaceMove::Hull_t&);
AirResponse ReadAirResponse(const prediction::State&);
float JumpError();
std::optional<int> JumpTick();
void NotifyHit(const char *);
}
