#pragma once

#include <cstdint>
#include <functional>
#include <vector>

class CUserCmd;
class CCSPlayerController;
class C_CSPlayerPawn;

// Port of solace's prediction runner (solace_fixed.dll 0x18074e450, its "command start" 0x180787e90 and the trial depth
// counter 0x180787400). risebug / head surf / no land plan by running the game's own movement on trial commands:
//
//   1. the local player is snapshotted: ~150 named fields of the pawn, its weapon / aim punch / camera services and the
//      active weapon, the whole movement services object from +0x48, the scene node block, the globals the movement
//      reads, the prediction random seed and the predicted-player pointer (the same list and order as solace);
//   2. every tick: the globals (curtime = tick / 64, frametime = 1 / 64, tickcount = tick), the controller's tick base,
//      movement services vtable[47] (the cmd's random seed, the predicted player), the services' RunCommand
//      (client.dll, solace's fn7: SetupMove / ProcessMovement / FinishMove) and vtable[48];
//   3. the callback reads the player after the tick (return true to stop);
//   4. every saved byte is written back.
namespace RunCommandTrial
{
	// the client.dll functions and globals were found (logged once when not: "[prediction] disabled: required helper
	// unavailable")
	bool Ready();

	// A trial: the commands in `before` first (commands the game has not predicted yet, the callback does not see them),
	// then `ticks` ticks of pCommand. onTick gets 1 for the first tick of pCommand, 2 for the next (the same command again)
	// ... and stops the trial by returning true. Returns the ticks run (0: no trial).
	// game: solace's mode 1 (its risebug and head surf trials), every command through the game's own PlayerRunCommand
	// (services vtable[32]) instead of step 2 above.
	int Run(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::vector<CUserCmd*>& before, int ticks,
		const std::function<bool(int tick)>& onTick, bool game = false);

	// The commands between the services' m_nLastCommandNumberProcessed and pCommand that the game has not predicted yet
	// (solace 0x180787e90 capped at 8; botox 64 for high ping. False when there are more or one cannot be read).
	bool Unpredicted(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, std::vector<CUserCmd*>& out);

	// First call per cmd runs the game's prediction Update up to cmd - 1 (Mori/Reverie update_prediction): online a fresh
	// server snapshot is re-predicted before the start is read.
	// solace 0x180787e90: atStart runs with the player at the start of pCommand's tick (right away when the game predicted
	// everything before it, else at the end of a trial that replays the unpredicted commands first). False: no start.
	bool CommandStart(CCSPlayerController* pController, C_CSPlayerPawn* pPawn, CUserCmd* pCommand, const std::function<void()>& atStart);

	// solace 0x180747260: the scene node's m_vecOrigin while it is within a frame of interpolation of the rendered origin
	// (2 ticks of the pawn's speed + 0.5 units), else the rendered origin (0x180746b10)
	bool PredictedOrigin(C_CSPlayerPawn* pPawn, float out[3]);

	// a trial is running right now (the game's movement code is inside our CreateMove)
	bool Running();

	// the command of the running trial: 1 = the first tick of the tested one, 0 and less = those before it
	int CommandIndex();

	// trials run since the dll was loaded
	uint64_t Trials();

	// the running tick is the trial's first and runs from the live pawn (no reused replay start): the state the game's newest
	// predicted piece left
	bool LiveTick();

	// debug ( eb camera bob 12-04 ): z of the node's abs / local / wrapped / rendered origin, the bytes at m_name + 4 / + 5 and
	// the pawn's m_nInterpolationLatchDirtyFlags
	bool DebugNode(C_CSPlayerPawn* pPawn, float z[4], uint8_t bytes[3]);

	// the scene node's m_vecOrigin as prediction left it (never the drawn / interpolated one)
	bool NodeOrigin(C_CSPlayerPawn* pPawn, float out[3]);
}
