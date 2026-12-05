#pragma once
#include "physics.h"
#include <array>
#include <cstdint>
#include <vector>
class CUserCmd;
class CCSPlayerController;
class C_CSPlayerPawn;
namespace mori::movement::shared
{
void initialize();void reset();
bool velocity_encoding(void *pawn,std::array<physics::Coder_t,3> &);
// Checked, read-only starting state (botox RunCommandTrial::CommandStart), cvars, hull and encoder capture.
// before = the commands the game has not predicted yet (RunCommandTrial::Unpredicted), for the caller's own trials.
bool capture_reference(CUserCmd *,CCSPlayerController *,C_CSPlayerPawn *,void *movement,unsigned actor,unsigned sequence,
    physics::State_t &,physics::MoveVars_t &,std::vector<CUserCmd *> &before,const char *&reason);
// SEH guarded memcpy (Mori native::copy)
bool copy(const void *from,void *to,std::size_t size);
// client.dll movement trace (Mori velocity_jb::native_trace, build 14201 RVAs 0x8e0b20 / 0x8bdac0 / 0x8e11e0, found by signature)
struct TraceApi
{
    using Hull=void(__fastcall *)(void *context,void *result,const void *start,const void *end,const void *bounds,void *filter);
    using Filter=void *(__fastcall *)(void *filter,void *pawn,std::uint64_t mask,int group);
    using Mask=std::uint64_t(__fastcall *)(void *movement);
    Hull hull{};Filter filter{};Mask mask{};std::uint32_t context{};
    bool ready() const {return hull&&filter&&mask&&context&&context<0x2000;}
};
const TraceApi &trace_api();
}
