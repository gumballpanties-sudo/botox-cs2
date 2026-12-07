#pragma once
// Edgesurf solver: a second texturebug controller on the head surf's command, for advanced head surf.
#include <limits>
struct CUserCmd;
namespace movement::texturebug
{
struct EdgeCandidate
{
    bool owns{},hit{},holding{},fault{};
    int quality{},catch_in=(std::numeric_limits<int>::max)();
};
EdgeCandidate solve_edgesurf(CUserCmd*,void* pawn,void* movement,void* controller,unsigned id,unsigned sequence,double allowance,bool reverse_brake);
bool replay_edgesurf(CUserCmd*);
void reset_edgesurf();
void stage_edgesurf();
void resolve_edgesurf(bool selected);
bool edgesurf_continuation(unsigned actor,unsigned sequence);
}
