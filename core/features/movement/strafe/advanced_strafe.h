#pragma once
// advanced autostrafe (autostrafe type 1, air strafer + air stuck): decided on a cmd's first pass
// (PlanStrafe), written on every pass (RunLast -> EmitStrafe).
class CUserCmd;
namespace AirStuckVars
{
// autostrafe type: 0 normal, 1 advanced
inline int Type = 0;
}
namespace AdvancedStrafe
{
void Plan(CUserCmd* pCommand);
bool Emit(CUserCmd* pCommand);
void Reset();
}
