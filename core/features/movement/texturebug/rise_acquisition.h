#pragma once
#include <array>

class CUserCmd;
namespace movement::stuck
{
struct RiseProposal
{
    bool valid{},fault{},limited{};
    float yaw{},key{},when=-1.f,phase_yaw{};
    std::array<float,2> normal{};
    double plane{};
    std::array<float,3> origin{},velocity{};
    int jump_tick{};
    unsigned trials{},steps{},traces{};
    const char* reason="Rise acquisition not searched";
};
RiseProposal acquire_rise(CUserCmd*,void* pawn,void* movement,void* controller,unsigned actor,unsigned sequence,
                         double milliseconds,unsigned trials,unsigned steps,unsigned traces);
}
