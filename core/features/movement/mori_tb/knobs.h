#pragma once
// Mori texturebug options.h knobs the Lumia path reads (lead wires config + menu). Luxe-only knobs are not here.
#include "../solace_vars.h"

namespace MoriTb
{
	inline float SearchMs = 7.9f;     // "search ms", clamp 0.5 .. 50
	inline bool AutoCrouch = true;    // "auto crouch"
	inline bool Diagnostics = false;  // Mori Settings::Debug::TextureBugLog (debug.log lines -> MESSAGE_INFO)
}

// Mori texturebug AirStuckOptions (movement_page.cpp "airstuck" row)
namespace MoriAs
{
	inline bool Enabled = false;          // "airstuck"
	inline Keybind Key;                   // "airstuck key"
	inline bool Silent = true;            // "silent"
	inline bool HitNotification = false;  // "hit notification"
	inline float SearchMs = 7.9f;         // "search allowance", 0.5 .. 50 ms
}
