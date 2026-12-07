#pragma once

#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../../../config/variables.h"

namespace MovementInternal::GroundCommon
{
	// a hull trace whose result is only read when the trace ran
	inline bool Hull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace)
	{
		trace = CGameTrace{};
		return TimedTraceHull(caller, start, end, mins, maxs, &trace);
	}

	inline float BaseYaw(CUserCmd* pCommand, const PreState& pre)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		return pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.BaseYaw;
	}
}
