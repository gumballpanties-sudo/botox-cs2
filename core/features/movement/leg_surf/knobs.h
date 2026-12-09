#pragma once

// leg surf engine knobs (config + menu), one set for the pixel surf and texture bug binds
namespace LegSurfVars
{
	inline bool DuckPose = true;    // "use duck pose"
	inline bool Accel = false;      // "acceleration"
	inline bool AccelLegit = false; // "legit acceleration": gain only while the mouse turns, to its side
	inline float AssistFov = 30.f;  // "assist max fov", 0 = off
	inline int AssistTicks = 32;    // "assist max ticks", 0 = off
}
