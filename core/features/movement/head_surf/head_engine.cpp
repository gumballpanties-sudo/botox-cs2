#include "../movement_internal.h"
#include "../shared/trick_plan.h"
#include "../leg_surf/leg_surf.h"
#include "../../../config/variables.h"

// ---- head surf hybrid: the old head surf first, the leg surf engine's head mode (Interium Head Surf) on cmds it does not steer ----

namespace MovementInternal
{
	namespace
	{
		uint32_t EngineCommand = 0;  // the cmd the engine owns through the head surf bind
		uint32_t HeadHitCommand = 0; // the last kept head cmd reported by the engine
		ULONGLONG HandLog = 0;
		int Handed = 0, Owned = 0;

		bool HeadBind()
		{
			return Variables::Misc::HeadSurf && Variables::Misc::HeadSurfKey.IsActive();
		}

		// a kept head catch / hold of the engine with the hs bind held (any slot's call; without it the tb bind's own head = tb), named once per run of head cmds
		void ReportHeadHit(uint32_t command)
		{
			if (!HeadBind() || LegSurfHitCommand + 1 != command || LegSurfHitType != 1 || !LegSurfLastHead)
				return;
			const bool fresh = HeadHitCommand + 1 != LegSurfHitCommand;
			HeadHitCommand = LegSurfHitCommand;
			if (!fresh)
				return;
			MESSAGE_INFO("[headsurf] engine hit: head catch kept at cmd %u (%d kept cmds in the ride)", LegSurfHitCommand, LegSurfRideCmds);
			TrickCore::DetectionLine(detect_hs, "headsurfed");
			Movement::PlayTrickSound(Movement::trick_sound_hs);
		}
	}

	bool HeadEngineWanted(uint32_t command)
	{
		return HeadBind() && !(HeadSurfActive && EngineCommand + 1 != command);
	}

	void HeadSurfEngine(CUserCmd* pCommand, const PreState& pre)
	{
		if (!pCommand)
			return;
		const uint32_t command = pCommand->CommandNumber;
		if (HeadBind() && LegSurfRanCommand != command)
		{
			const bool free = !HeadSurfActive && !PixelSurfActive && !PixelRecodeActive && !EdgeBugActive && !EdgeSkipActive && !EdgeAssistMoves(command) &&
				!TextureBugActive && !RiseBugActive;
			// one engine call per cmd: with the head surf steering it only ends the engine's ride
			const bool owns = LegSurfBindRun(pCommand, pre, false, free, free);
			if (owns)
			{
				HeadSurfActive = true;
				EngineCommand = command;
			}
			if (free)
			{
				++Handed;
				Owned += owns;
				if (TrickCore::Every(HandLog, 1000))
				{
					MESSAGE_INFO("[headsurf] engine: %d of %d cmds the head surf did not steer taken by the engine (head mode)", Owned, Handed);
					Handed = Owned = 0;
				}
			}
		}
		ReportHeadHit(command);
	}

	bool WriteHeadSurfRide(CUserCmd* pCommand)
	{
		HeadSurfWeapon(pCommand);
		if (HeadSurfActive && EngineCommand == pCommand->CommandNumber && LegSurfWrite(pCommand))
			return true;
		return WriteHeadSurf(pCommand);
	}
}
