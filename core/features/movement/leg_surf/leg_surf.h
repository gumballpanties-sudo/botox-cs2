#pragma once

#include "leg_surf_internal.h"

namespace MovementInternal
{
	// first pass of a cmd: search, then the plan kept only if the game's own movement lands where the search said
	void LegSurfRun(CUserCmd* pCommand, const PreState& pre, const LegSurf::Switches& sw, bool& owns);
	// RunLast / later passes: the kept plan written again. True: this cmd is the leg surf's
	bool LegSurfWrite(CUserCmd* pCommand);

	extern bool LegSurfActive;
	// hit notification, set on the cmd after the kept one (as the original reports it a tick late)
	extern uint32_t LegSurfHitCommand; // the kept cmd
	extern int LegSurfHitType;         // LegSurf::Kind: 1 surf, 4 bounce, 5 air stuck
	extern bool LegSurfLastHead;
	extern int LegSurfRideCmds;        // kept cmds of the ride at that hit: 1 = a new ride
}
