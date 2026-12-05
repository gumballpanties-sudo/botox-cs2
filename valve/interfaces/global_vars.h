#pragma once

#include "interfaces.h"

// The engine's global variables (current time, tick count, ...). solace's class on botox's Interfaces::ppGlobalVars
// (same signature "48 8B 0D ? ? ? ? 84 C0 41 8B C6 F3 0F 10 41 30").
class GlobalVars {
public:
	static int GetTickCount()
	{
		uint8_t* base = Base();
		return base ? *reinterpret_cast<int*>(base + 0x44) : 0;
	}

	// the game's current time in seconds (+0x30, what the sig's movss reads; the radar compares it with its own times)
	static float CurTime()
	{
		uint8_t* base = Base();
		return base ? *reinterpret_cast<float*>(base + 0x30) : 0.f;
	}

	// The struct itself, for fields there is no getter for: +0x38 the interpolation fraction of the frame, +0x40 a byte the
	// aim punch (client 0x852860) reads as "evaluate at the tick, without the frame's fraction" (set while predicting),
	// +0x44 the tick.
	static uint8_t* Base()
	{
		return reinterpret_cast<uint8_t*>(Interfaces::GlobalVars());
	}

	static float InterpolationFraction()
	{
		uint8_t* base = Base();
		if (!base)
			return 0.f;

		const float fraction = *reinterpret_cast<float*>(base + 0x38);
		return (fraction >= 0.f && fraction <= 1.f) ? fraction : 0.f;
	}
};
