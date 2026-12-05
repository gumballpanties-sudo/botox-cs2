#pragma once
#include <array>

class CUserCmd;
namespace mori::movement::solace_port
{
struct RiseProposal
{
    bool valid{},fault{},limited{},on_rail{},ducked{};
    float yaw{},key{},when=-1.f,phase_yaw{};
    std::array<float,2> normal{};
    double plane{},milliseconds{};
    std::array<float,3> origin{},velocity{};
    int jump_tick{};
    unsigned trials{},steps{},traces{};
    const char* reason="Rise acquisition not searched";
};
RiseProposal acquire_rise(CUserCmd*,void* pawn,void* movement,void* controller,unsigned actor,unsigned sequence,
                         double milliseconds,unsigned trials,unsigned steps,unsigned traces);
}
