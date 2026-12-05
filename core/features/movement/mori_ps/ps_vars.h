#pragma once

// Mori pixelsurf menu knobs (MoriClient GUI pixelsurf_controls.h), Mori defaults. Bind / chat log stay
// Variables::Misc::PixelSurfRecode*.
namespace MoriPs
{
	inline bool StrafeToEdge = true;     // "strafe assist"
	inline bool AlwaysStrafe = false;    // "always strafe" (under strafe assist)
	inline bool SpeedBoost = false;      // "speed boost": blob byte 0xF (Luxe m_bAccelerate, route kind 5)
	inline bool LookAhead = false;      // "look ahead"
	inline float SearchAngle = 45.f;     // "search angle" 0 .. 180 deg
	inline bool HitPoint = false;        // "hit point"
	inline int SearchSteps = 8;          // "search steps" 1 .. 128
	inline float CpuMs = 4.f;            // "CPU per command" 0.2 .. 8 ms
	inline int Intervals = 1200;         // "movement trace allowance" 64 .. 4096
	inline int HitPointColor[4] = { 120, 170, 255, 255 }; // Mori draws with its theme accent
}
