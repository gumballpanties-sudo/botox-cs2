#pragma once
// Mori advanced autostrafe (autostrafe_type 1, Reverie AirStrafer / AirStuck) on botox: decided on a cmd's first pass
// (PlanStrafe), written on every pass (RunLast -> EmitStrafe).
class CUserCmd;
namespace MoriAs
{
// Mori movement.autostrafe_type: 0 normal (botox velocity strafe), 1 advanced
inline int Type = 0;
}
namespace MoriStrafe
{
void Plan(CUserCmd* pCommand);
bool Emit(CUserCmd* pCommand);
void Reset();
}
