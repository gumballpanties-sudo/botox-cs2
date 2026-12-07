#pragma once
// AirStuck acquisition host (rise_budget, acquire_rise, acquire_head_stuck) on the movement trial layer.
#include "../texturebug/rise_acquisition.h"
#include "../texturebug/head_wallbug.h"
#include <functional>
#include <vector>

class CUserCmd;
class CCSPlayerController;
class C_CSPlayerPawn;
namespace MovementInternal { struct PreState; }

namespace AirStuckCore
{
	bool rise_acquisition_active();
	bool rise_acquisition_budget();
	void head_acquisition_phase(bool entering);

	// One trace of the acquisition budget (true when no acquisition runs). TrickCore::TraceHull calls it.
	bool TakeTrace();

	// RunCommandTrial::Ready / Run with the acquisition's trial / step budget
	bool Ready();
	int Run(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::vector<CUserCmd*>& before, int ticks,
		const std::function<bool(int tick)>& onTick, bool game = false);

	// risebug.cpp / head_surf.cpp
	void plan_air_stuck_rise(CUserCmd*, const MovementInternal::PreState&, unsigned actor, movement::stuck::RiseProposal&);
	void plan_air_stuck_head(CUserCmd*, const MovementInternal::PreState&, unsigned actor, movement::stuck::head_wallbug::Work&);
	void reset_air_stuck_head();
	bool write_air_stuck_head(CUserCmd*);
	// the walls / lips cache outside an acquisition's trace + time budget (a lip try = 60 traces of its 176)
	void scan_air_stuck_lips(CUserCmd*);
}

namespace movement::stuck
{
	head_wallbug::Work acquire_head_stuck(CUserCmd*, void* pawn, void* movement, void* controller, unsigned actor, unsigned sequence,
		double milliseconds, unsigned trials, unsigned steps, unsigned traces);
	void reset_head_stuck();
	bool head_stuck_retained();
	// The published head stuck is not this command's any more
	void drop_head_stuck();
	// True when cmd is the published head stuck's command; wrote = its move is in cmd again
	bool finish_head_stuck(CUserCmd* cmd, bool& wrote);
}
