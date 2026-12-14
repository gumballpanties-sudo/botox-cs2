#include "../leg_surf/leg_surf.h"
#include "../leg_surf/knobs.h"
#include "../texturebug/knobs.h"

// ---- pixelsurf: the ps bind on the leg surf engine (leg only, plus bounce while the bounce bind is held too) ----

namespace MovementInternal
{
	uint32_t LegSurfRanCommand = 0;
	bool LegSurfHeadWanted = false;

	bool LegSurfBindRun(CUserCmd* pCommand, const PreState& pre, bool leg, bool head, bool bounce, bool tb)
	{
		// the bounce and air stuck binds ride along on whichever slot makes the cmd's engine call
		const bool bounceBind = bounce && Variables::Misc::Bounce && Variables::Misc::BounceKey.IsActive();
		LegSurf::Switches sw;
		sw.Leg = leg;
		sw.Head = head;
		sw.Bounce = bounceBind && Variables::Misc::BounceLeg;
		sw.HeadBounce = bounceBind && Variables::Misc::BounceHead;
		sw.AirStuck = bounce && AirStuckVars::Enabled && AirStuckVars::Key.IsActive();
		// the engine's boost flips its lean inside the tick: never legit
		sw.Accel = LegSurfVars::Accel && !LegSurfVars::AccelLegit;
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
			// the hs knob joins only with the hs bind's head (the tb bind's own head lines keep the tb duck pose)
			sw.DuckPose = LegSurfVars::DuckPose && (!(head && LegSurfHeadWanted) || Variables::Misc::HeadSurfDuckPose);
			sw.AssistFov = tb ? Variables::Misc::TextureBugAssistFov : LegSurfVars::AssistFov;
			sw.MaxTicks = tb ? Variables::Misc::TextureBugAssistTicks : LegSurfVars::AssistTicks;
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

		// pinned = airborne cmds in a row that moved under PIN_MOVE u, z flat; cleared PIN_DROP u under it, PIN_AWAY u off it, or landed
		constexpr int PIN_CMDS = 8;
		constexpr float PIN_MOVE = 1.f, PIN_DROP = 2.f, PIN_AWAY = 48.f;

		struct Pin
		{
			uint32_t Last = 0, FoundAt = 0;
			int Count = 0;
			Vector3D Trail[PIN_CMDS];
			bool On = false;
			Vector3D At;
		} pin;
	}

	bool SurfLetGo(uint32_t command, const PreState& pre)
	{
		// the air stuck bind's hang is the point of it
		if (AirStuckVars::Enabled && AirStuckVars::Key.IsActive())
		{
			pin = Pin{};
			return false;
		}

		if (pin.Last != command)
		{
			// a gap in the cmds = the bind was let go (or nothing ran): start over
			const bool gap = pin.Last + 1 != command;
			if (pre.OnGround || gap)
				pin.Count = 0;
			pin.Last = command;
			pin.Trail[pin.Count % PIN_CMDS] = pre.Origin;
			++pin.Count;

			if (pin.On && (gap || pre.OnGround || pre.Origin.z < pin.At.z - PIN_DROP || hypotf(pre.Origin.x - pin.At.x, pre.Origin.y - pin.At.y) > PIN_AWAY))
				pin.On = false;

			if (!pin.On && pin.Count >= PIN_CMDS)
			{
				bool still = true;
				for (const Vector3D& p : pin.Trail)
					still = still && hypotf(p.x - pre.Origin.x, p.y - pre.Origin.y) < PIN_MOVE && std::fabs(p.z - pre.Origin.z) < 0.1f;
				if (still)
				{
					pin.At = pre.Origin;
					pin.FoundAt = command;
					pin.Count = 0;
				}
			}
		}
		return pin.On && pin.FoundAt != command;
	}

	// the let-go only starts once a ride moves off the wall (a pin found where no ride runs, e.g. a ladder, changes nothing)
	bool SurfPinned(uint32_t command)
	{
		if (pin.FoundAt != command || command == 0)
			return false;
		pin.On = true;
		return true;
	}

	// the ledge ride = ps bind only (user 12-09: tb must not lock onto edges). Not while the air stuck bind is held
	bool ClassicBindHeld()
	{
		return !(AirStuckVars::Enabled && AirStuckVars::Key.IsActive()) &&
			Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive();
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
