#pragma once
// Mori texturebug/native.h edgesurf solver: a second Lumia controller on the head surf's command, for advanced head surf
// (Mori solace_port adapter arbitration). Diagnostics-only Mori fields (stance, travel, predicted) dropped.
#include <limits>
struct CUserCmd;
namespace mori::movement::texturebug
{
struct EdgeCandidate
{
    bool owns{},hit{},holding{},forecast{},fault{};
    int quality{},trials{},catch_in=(std::numeric_limits<int>::max)();
    double milliseconds{};
    const char* reason="No seam candidate";
};
EdgeCandidate solve_edgesurf(CUserCmd*,void* pawn,void* movement,void* controller,unsigned id,unsigned sequence,double allowance,bool reverse_brake);
bool replay_edgesurf(CUserCmd*);
void reset_edgesurf();
void stage_edgesurf();
void resolve_edgesurf(bool selected);
bool edgesurf_continuation(unsigned actor,unsigned sequence);
}
