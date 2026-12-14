#pragma once
// Texturebug knobs (config + menu).
#include "../shared/move_vars.h"

namespace TextureBugVars
{
	inline float SearchMs = 7.9f;     // "search ms", clamp 0.5 .. 50
	inline bool AutoCrouch = true;    // "auto crouch"
	inline bool Diagnostics = false;  // Settings::Debug::TextureBugLog (debug.log lines -> MESSAGE_INFO)
}

// Surf Glue = Interium Texture Bug "Air Stuck" ("surf glue" menu row)
namespace SurfGlueVars
{
	inline bool Enabled = false;          // "surf glue"
	inline Keybind Key;                   // "surf glue key"
}
