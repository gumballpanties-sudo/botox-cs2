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
		// the bounce and surf glue binds ride along on whichever slot makes the cmd's engine call
		const bool bounceBind = bounce && Variables::Misc::Bounce && Variables::Misc::BounceKey.IsActive();
		LegSurf::Switches sw;
		sw.Leg = leg;
		sw.Head = head;
		sw.Bounce = bounceBind && Variables::Misc::BounceLeg;
		sw.HeadBounce = bounceBind && Variables::Misc::BounceHead;
		sw.SurfGlue = bounce && SurfGlueVars::Enabled && SurfGlueVars::Key.IsActive();
		// the engine's boost flips its lean inside the tick: never legit
		sw.Accel = LegSurfVars::Accel && !LegSurfVars::AccelLegit;
		// a rising tick only searches bounces: the bounce bind's own duck pose / assist
		if (sw.AnyBounce() && (pre.Velocity.z > LegSurf::RISE_VZ || (!leg && !head && !sw.SurfGlue)))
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
			sw.Quick = tb;
			sw.AssistFov = tb ? Variables::Misc::TextureBugAssistFov : LegSurfVars::AssistFov;
			sw.MaxTicks = tb ? Variables::Misc::TextureBugAssistTicks : LegSurfVars::AssistTicks;
		}
		// the surf glue bind alone: ps assist knobs. Deviation: no duck pose (Interium passes its one Use Duck Pose, J1 L39);
		// never a forced duck, and lab 12-14 hangs halve with it (air 14.0 -> 7.2 %)
		if (sw.SurfGlue && !leg && !head && !sw.AnyBounce())
			sw.DuckPose = false;
		bool owns = false;
		LegSurfRun(pCommand, pre, sw, owns);
		LegSurfRanCommand = pCommand->CommandNumber;
		return owns;
	}

	void PixelSurfClassic(CUserCmd* pCommand, const PreState& pre);
	bool WritePixelSurfClassic(CUserCmd* pCommand);
	extern uint32_t ClassicUnderCommand; // pixelsurf_classic.cpp
	extern uint32_t ClassicLostCommand;
	extern float ClassicLostWall[3];
	extern uint32_t LegSurfRideCommand;  // leg_surf.cpp

	namespace
	{
		uint32_t ClassicCommand = 0;
		uint32_t OwnedCommand = 0; // last cmd the ps bind's ride (classic or engine) owned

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
		// the surf glue bind's hang is the point of it
		if (SurfGlueVars::Enabled && SurfGlueVars::Key.IsActive())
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

	// the tb bind takes a lip at the head like a texturebug, no ride along it (user 12-16): HEAD_HOLD held cmds, then no head lines until
	// the top of the hull is HEAD_CLEAR under the lip. The hs bind rides lips
	bool TextureBugHeadOff(uint32_t command, const PreState& pre)
	{
		constexpr int HEAD_HOLD = 3;
		constexpr float HEAD_CLEAR = 1.f;
		static int held = 0;
		static float lip = 0.f;

		const float top = pre.Origin.z + pre.Maxs.z;
		if ((Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive()) || pre.OnGround || top < lip - HEAD_CLEAR)
			held = 0;
		// the engine names a cmd's hold at the next cmd's search: this is the one before the last
		if (LegSurfHitCommand != 0 && LegSurfHitCommand + 2 == command && LegSurfHitType == 1 && LegSurfLastHead)
		{
			if (held++ == 0)
				lip = top;
			if (held + 1 == HEAD_HOLD)
				MESSAGE_INFO("[texturebug] head lip let go after %d held cmds, top z %.3f", HEAD_HOLD, top);
		}
		return held + 1 >= HEAD_HOLD;
	}

	// the ledge ride = ps bind only (user 12-09: tb must not lock onto edges). Not while the surf glue bind is held
	bool ClassicBindHeld()
	{
		return !(SurfGlueVars::Enabled && SurfGlueVars::Key.IsActive()) &&
			Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive();
	}

	// hybrid: the ledge ride first (it holds the edge), the leg surf engine on cmds the ride does not steer
	// (tb bind alone: the engine runs at the tb slot, after edgebug)
	static void PixelSurfOwn(CUserCmd* pCommand, const PreState& pre)
	{
		if (!pCommand)
			return;
		const uint32_t command = pCommand->CommandNumber;
		const bool bind = Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive();

		// an engine ride (commit or hold) last cmd keeps the cmd, like the tb bind (lab 12-14: the classic ride broke commit plans and landed the box on the clip lip)
		if (bind && LegSurfRideCommand != 0 && LegSurfRideCommand + 1 == command && LegSurfBindRun(pCommand, pre, true, LegSurfHeadWanted))
		{
			PixelSurfActive = PixelRecodeActive = true;
			OwnedCommand = command;
			return;
		}

		PixelSurfClassic(pCommand, pre);
		// user 12-14 "ps catches it like tb, no crouch": no ride and the ride's ledge is over the falling feet (nuke clip lip -96 under the
		// -92 cap): the engine and its duck pose catch get the cmd first (it refuses to run while the ride's flags are up), the ride's
		// wall search stays in the cmd when the engine owns none. One engine search a cmd
		if (PixelRecodeActive && ClassicUnderCommand == command && bind && LegSurfRanCommand != command)
		{
			PixelSurfActive = PixelRecodeActive = false;
			if (LegSurfBindRun(pCommand, pre, true, LegSurfHeadWanted))
			{
				PixelSurfActive = PixelRecodeActive = true;
				OwnedCommand = pCommand->CommandNumber;
				return;
			}
			PixelSurfActive = PixelRecodeActive = true;
		}
		// the ledge ride holds none this cmd (a ledge flush in the wall, a joint between two blocks over it): the thin line keeper,
		// the ride's cmd stays else
		if (PixelRecodeActive && ClassicLostCommand == command && bind && LegSurfRanCommand != command)
		{
			PixelSurfActive = PixelRecodeActive = false;
			LegSurfTakeOver(command, ClassicLostWall[0], ClassicLostWall[1], ClassicLostWall[2], pre.Origin);
			const bool kept = LegSurfBindRun(pCommand, pre, true, false);
			PixelSurfActive = PixelRecodeActive = true;
			if (kept)
			{
				OwnedCommand = command;
				return;
			}
		}
		if (PixelRecodeActive)
		{
			ClassicCommand = OwnedCommand = pCommand->CommandNumber;
			return;
		}

		if (!bind || LegSurfRanCommand == command)
			return;
		if (LegSurfBindRun(pCommand, pre, true, LegSurfHeadWanted))
		{
			PixelSurfActive = PixelRecodeActive = true;
			OwnedCommand = command;
		}
	}

	void PixelSurfRide(CUserCmd* pCommand, const PreState& pre)
	{
		PixelSurfOwn(pCommand, pre);
		// the guard's cmd is written by the engine's LegSurfWrite
		if (pCommand && ClassicBindHeld() && LegSurfSeamGuard(pCommand, pre, PixelRecodeActive && OwnedCommand == pCommand->CommandNumber))
		{
			PixelSurfActive = PixelRecodeActive = true;
			OwnedCommand = pCommand->CommandNumber;
			ClassicCommand = 0;
			// the tb / hs slot would take the guard's plan for its own ride
			LegSurfRanCommand = pCommand->CommandNumber;
		}
	}

	// user 12-14: jb + ps binds both on = ps wins. A landing within 8 cmds of a ps ride is the ps spot's, not a jumpbug's
	bool PixelSurfHoldsLanding(uint32_t command)
	{
		constexpr uint32_t PS_LANDING_CMDS = 8;
		return Variables::Misc::PixelSurf && Variables::Misc::PixelSurfKey.IsActive() && OwnedCommand != 0 && command - OwnedCommand <= PS_LANDING_CMDS;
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
