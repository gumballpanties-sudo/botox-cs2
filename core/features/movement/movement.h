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

	// end of every CreateMove pass: the cmd's forward / left and held keys as it goes out, the start of the next tick
	static void NoteSent(CUserCmd* pCommand);

	// the risebug's and head surf's picture in the world (with the ESP)
	static void Paint();

	// detection sounds (combo: none / 4 wavs / custom in C:\botox-cs2\sounds), shared/trick_sound.cpp
	enum TrickSound { trick_sound_eb, trick_sound_ps, trick_sound_tb, trick_sound_hit, trick_sound_hs, trick_sound_es, trick_sound_ls, trick_sound_max };

	// any game / event thread: only queues, a worker loads / plays (no file io here); hit sound has its own voice
	static void PlayTrickSound(int trick);

	// Present thread (where the menu writes the file names): copies the custom file names for the worker
	static void SyncTrickSoundFiles();

	// botox eject: stops every voice, joins the worker
	static void StopTrickSounds();
};
