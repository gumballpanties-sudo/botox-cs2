#pragma once
// Mori solace_port/adapter.cpp AirStuck acquisition host (rise_budget, acquire_rise, acquire_head_stuck) on botox's solace layer.
#include "rise_acquisition.h"
#include "head_wallbug.h"
#include <functional>
#include <vector>

class CUserCmd;
class CCSPlayerController;
class C_CSPlayerPawn;
namespace MovementInternal { struct PreState; }

namespace MoriAirStuck
{
	// Mori reference::rise_acquisition_active / rise_acquisition_budget / head_acquisition_phase
	bool rise_acquisition_active();
	bool rise_acquisition_budget();
	bool head_acquisition_phase(bool entering);

	// Mori host trace(): one trace of the acquisition budget (true when no acquisition runs). SolacePort::TraceHull calls it.
	bool TakeTrace();

	// Mori host RunCommandTrial::Ready / Run: botox's with the acquisition's trial / step budget
	bool Ready();
	int Run(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::vector<CUserCmd*>& before, int ticks,
		const std::function<bool(int tick)>& onTick, bool game = false);

	// risebug.cpp / head_surf.cpp (Mori reference::plan_air_stuck_rise / plan_air_stuck_head / reset / write)
	void plan_air_stuck_rise(CUserCmd*, const MovementInternal::PreState&, unsigned actor, mori::movement::solace_port::RiseProposal&);
	void plan_air_stuck_head(CUserCmd*, const MovementInternal::PreState&, unsigned actor, mori::movement::solace_port::head_wallbug::Work&);
	void reset_air_stuck_head();
	bool write_air_stuck_head(CUserCmd*);
}

namespace mori::movement::solace_port
{
	head_wallbug::Work acquire_head_stuck(CUserCmd*, void* pawn, void* movement, void* controller, unsigned actor, unsigned sequence,
		double milliseconds, unsigned trials, unsigned steps, unsigned traces);
	void reset_head_stuck();
	bool head_stuck_retained();
	// Mori yield(false): the published head stuck is not this command's any more
	void drop_head_stuck();
	// Mori finish(): true when cmd is the published head stuck's command; wrote = its move is in cmd again
	bool finish_head_stuck(CUserCmd* cmd, bool& wrote);
}
