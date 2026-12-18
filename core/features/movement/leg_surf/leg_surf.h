#pragma once

#include "leg_surf_internal.h"

namespace MovementInternal
{
	// first pass of a cmd: search, then the plan kept only if the game's own movement lands where the search said
	void LegSurfRun(CUserCmd* pCommand, const PreState& pre, const LegSurf::Switches& sw, bool& owns);
	// this cmd of another ride on the wall (normal, the box's gap): LegSurfRun tries the thin line keeper on it and nothing else
	void LegSurfTakeOver(uint32_t command, float nx, float ny, float gap, const Vector3D& origin);
	// after a ps / tb ride wrote its cmd: true = that cmd (or the next ones) stops the box at a seam another move gets past, that move is in the cmd
	// owned = a ride has the cmd; else only a step out begun last cmd goes on
	bool LegSurfSeamGuard(CUserCmd* pCommand, const PreState& pre, bool owned);
	// RunLast / later passes: the kept plan written again. True: this cmd is the leg surf's
	bool LegSurfWrite(CUserCmd* pCommand);

	extern bool LegSurfActive;
	// hit notification, set on the cmd after the kept one (as the original reports it a tick late)
	extern uint32_t LegSurfHitCommand; // the kept cmd
	extern int LegSurfHitType;         // LegSurf::Kind: 1 surf, 4 bounce, 5 surf glue
	extern bool LegSurfLastHead;
	extern int LegSurfRideCmds;        // kept cmds of the ride at that hit: 1 = a new ride

	// pixelsurf.cpp: a ps / tb ride hung at a wall across the ledge (inside corner, vertical seam). Under 1 u/s on the edge the game's
	// stop-dead zeroes the velocity every tick, so letting go alone leaves the player there.
	// SurfLetGo: every cmd, first thing of a ride; true = clearing a pin, no ride. SurfPinned: this cmd found a pin (the call starts the let-go), the ride
	// that owns it writes one move off its wall
	bool SurfLetGo(uint32_t command, const PreState& pre);
	bool SurfPinned(uint32_t command);
}
