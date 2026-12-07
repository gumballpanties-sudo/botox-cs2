#pragma once

#include "../../../valve/structs/c_user_cmd.h"

#include <string>
#include <vector>

class Movement {
public:
	static void Run(CUserCmd* pCommand);

	// once everything else has had its say about the view angles of the command
	static void RunPost(CUserCmd* pCommand);

	// after anti-aim, the very last change to the cmd: the air strafe's sub-tick steps, written against the angles the
	// cmd finally carries
	static void RunLast(CUserCmd* pCommand);

	// autostop: the triggerbot or aimbot found something to shoot this command, the player is stopped dead in RunPost
	static void RequestStop(uint32_t commandNumber);

	// Jumpscout (ragebot, SSG 08 in the air): this jump's apex and what an air stop started now does, simulated from the
	// player before this cmd (its first pass) with the edgebug's air-movement sim (ceilings and ledges count).
	struct JumpScoutPlan
	{
		uint32_t AirSince = 0;    // the cmd this time in the air began (each jump, a bhop's too, starts a new one)
		float Speed = 0.f;        // horizontal speed before the cmd's tick
		float VelocityZ = 0.f;
		float Gravity = 800.f;
		int ApexTick = -1;        // the tick the rise ends in: 1 = this cmd's, 0 = already going down, -1 = later than simulated
		int StopTicks = -1;       // ticks the air stop from now takes to get under 5 u/s: 0 = already, -1 = not within SimTicks
		int StopTicksLater = -1;  // the same with the stop starting a tick later (the latest start is the last one that still makes it)
		int SimTicks = 0;         // ticks simulated (only as many as the decision needs)
		float SpeedAtApex = -1.f; // horizontal speed at the apex with the stop from now (-1: apex not simulated)
		bool LandsFirst = false;  // the ground (a ledge) comes before the apex
		bool Traced = false;      // the hull was traced (ceilings, ledges); else the plain arc
		float Brake = 0.f;        // u/s the air stop takes off in a tick at a surface friction of 1 (times BrakeScale)
		float Friction = 1.f;     // this tick's surface friction: 0.25 while rising no faster than 140 u/s (a quarter of the stop)
		float BrakeScale = 1.f;   // what the air stop really took off against the full air acceleration (learned)
		int BrakeRuns = 0;        // air stops that taught BrakeScale
	};

	// false on the ground, on a ladder / in water / noclip, or with the jumpscout off; cached per cmd
	static bool JumpScoutPredict(uint32_t commandNumber, JumpScoutPlan& out);

	// the jumpscout's air stop for this cmd (it holds for the cmd's later passes): RunLast pushes against the velocity for
	// as much of the tick as it takes to stop, holds still after that; the air strafe and your move keys give way
	static void RequestAirStop(uint32_t commandNumber);

	// The cmd moves this much forward / left (-1..1, in the frame of the angles it carries): base move, move keys and a
	// subtick step written to match, the way autostop does it. For anti-aim's movement fix.
	static void OverrideMove(CUserCmd* pCommand, float forward, float left);

	// The cmd's yaw was turned from fromYaw to toYaw (anti-aim, a silent shot): the move keeps going where the game built
	// it for. With sub-tick view angles the keys stay as they are and the steps carry the yaw back; without, the move is
	// turned into keys of the new yaw (rounded by the server to 8 directions).
	static void TurnMove(CUserCmd* pCommand, float fromYaw, float toYaw);

	// end of every CreateMove pass: the cmd's forward / left and held keys as it goes out, the start of the next tick
	static void NoteSent(CUserCmd* pCommand);

	// The sub-tick moments (bit n = n/64 of the tick, 1..63) a cmd that went out split its tick at: every piece of a tick
	// is an eye position in weapon services' shoot position history on the server. False when the cmd is not on record.
	static bool GetSentMoments(uint32_t commandNumber, uint64_t& moments);

	// the cmd still carries the move TurnMove wrote on it (forward / left and move keys); false when the game built them
	// again on a later pass, or TurnMove never wrote this cmd
	static bool MoveStillTurned(CUserCmd* pCommand);

	// a jump press (bhop, jumpbug, risebug) is in this cmd: the tick a hop lands and jumps
	static bool JumpsThisTick(uint32_t commandNumber);

	// the hull reaches the ground inside the tick of this cmd (in the air when it starts)
	static bool LandsThisTick(uint32_t commandNumber);

	// the pixelsurf's extreme assist has the player: the mouse must not turn the camera (MouseInput hook, any thread)
	static bool InputLocked();

	// the risebug's and head surf's picture in the world (with the ESP)
	static void Paint();

	// detection sounds (csgo combo: none / 4 wavs / custom in C:\botox-cs2\sounds), edgebug_sound.cpp
	enum TrickSound { trick_sound_eb, trick_sound_ps, trick_sound_tb, trick_sound_hit, trick_sound_hs, trick_sound_ls, trick_sound_max };

	// any game / event thread: only queues, a worker loads / plays (no file io here); hit sound has its own voice
	static void PlayTrickSound(int trick);

	// Present thread (where the menu writes the file names): copies the custom file names for the worker
	static void SyncTrickSoundFiles();

	// botox eject: stops every voice, joins the worker
	static void StopTrickSounds();
};
