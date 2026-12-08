#include "../leg_surf/leg_surf.h"
#include "../leg_surf/knobs.h"
#include "../texturebug/knobs.h"

// ---- pixelsurf: the ps bind on the leg surf engine (leg only, plus bounce while the bounce bind is held too) ----

namespace MovementInternal
{
	uint32_t LegSurfRanCommand = 0;
	bool LegSurfHeadWanted = false;

	bool LegSurfBindRun(CUserCmd* pCommand, const PreState& pre, bool leg, bool head, bool bounce)
	{
		// the bounce and air stuck binds ride along on whichever slot makes the cmd's engine call
		const bool bounceBind = bounce && Variables::Misc::Bounce && Variables::Misc::BounceKey.IsActive();
		LegSurf::Switches sw;
		sw.Leg = leg;
		sw.Head = head;
		sw.Bounce = bounceBind && Variables::Misc::BounceLeg;
		sw.HeadBounce = bounceBind && Variables::Misc::BounceHead;
		sw.AirStuck = bounce && AirStuckVars::Enabled && AirStuckVars::Key.IsActive();
		sw.Accel = LegSurfVars::Accel;
		// a rising tick only searches bounces: the bounce bind's own duck pose / assist
		if (sw.AnyBounce() && (pre.Velocity.z > LegSurf::RISE_VZ || (!leg && !head && !sw.AirStuck)))
		{
			sw.DuckPose = Variables::Misc::BounceDuckPose;
			sw.AssistFov = Variables::Misc::BounceAssistFov;
			sw.MaxTicks = Variables::Misc::BounceAssistTicks;
		}
		// the head surf bind alone: its own duck pose option, no surf assists
		else if (head && !leg)
			sw.DuckPose = Variables::Misc::HeadSurfDuckPose;
		else
		{
			sw.DuckPose = LegSurfVars::DuckPose && (!head || Variables::Misc::HeadSurfDuckPose);
			sw.AssistFov = LegSurfVars::AssistFov;
			sw.MaxTicks = LegSurfVars::AssistTicks;
		}
		// the air stuck bind alone: no duck pose; the assist steers to a line like the ps bind's
		if (sw.AirStuck && !leg && !head && !sw.AnyBounce())
			sw.DuckPose = false;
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

	// the ledge ride runs for the ps and the tb bind: engine alone caught 148 / 756 lab falls, hybrid 661.
	// Not for tb while the air stuck bind is held: its hang search needs the engine on every airborne cmd
	bool ClassicBindHeld()
	{
		return (Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive()) ||
			(Variables::Misc::TextureBug && Variables::Misc::TextureBugKey.IsActive() && !(AirStuckVars::Enabled && AirStuckVars::Key.IsActive()));
	}

	// hybrid: the ledge ride first (it holds the edge), the leg surf engine on cmds the ride does not steer
	// (tb bind alone: the engine runs at the tb slot, after edgebug)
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
		if (LegSurfBindRun(pCommand, pre, true, LegSurfHeadWanted))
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
