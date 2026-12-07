#include "../leg_surf/leg_surf.h"
#include "../leg_surf/knobs.h"

// ---- pixelsurf: the ps bind on the leg surf engine (leg only, plus bounce while the tb bind is held too) ----

namespace MovementInternal
{
	uint32_t LegSurfRanCommand = 0;

	bool LegSurfBindRun(CUserCmd* pCommand, const PreState& pre, bool leg, bool bounce)
	{
		LegSurf::Switches sw;
		sw.Leg = leg;
		sw.Bounce = bounce;
		sw.DuckPose = LegSurfVars::DuckPose;
		sw.Accel = LegSurfVars::Accel;
		sw.AssistFov = LegSurfVars::AssistFov;
		sw.MaxTicks = LegSurfVars::AssistTicks;
		bool owns = false;
		LegSurfRun(pCommand, pre, sw, owns);
		LegSurfRanCommand = pCommand->CommandNumber;
		return owns;
	}

	void PixelSurfClassic(CUserCmd* pCommand, const PreState& pre);
	bool WritePixelSurfClassic(CUserCmd* pCommand);

	namespace
	{
		uint32_t ClassicCommand = 0;
	}

	// hybrid: the ledge ride first (it holds the edge), the leg surf engine on cmds the ride does not steer
	void PixelSurfRide(CUserCmd* pCommand, const PreState& pre)
	{
		if (!pCommand)
			return;

		PixelSurfClassic(pCommand, pre);
		if (PixelRecodeActive)
		{
			ClassicCommand = pCommand->CommandNumber;
			return;
		}

		if (!Variables::Misc::PixelSurf || !Variables::Misc::PixelSurfKey.IsActive())
			return;
		const bool tb = Variables::Misc::TextureBug && Variables::Misc::TextureBugKey.IsActive();
		if (LegSurfBindRun(pCommand, pre, true, tb))
			PixelSurfActive = PixelRecodeActive = true;
	}

	// the kept plan once more, as the last thing that touches the cmd. True: this cmd is the pixelsurf's
	bool WritePixelSurfRide(CUserCmd* pCommand)
	{
		if (!PixelRecodeActive)
			return false;
		if (ClassicCommand == pCommand->CommandNumber)
			return WritePixelSurfClassic(pCommand);
		return LegSurfWrite(pCommand);
	}
}
