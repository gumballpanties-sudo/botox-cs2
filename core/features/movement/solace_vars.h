#pragma once

// solace's Variables::Misc settings as plain globals (donor names / types), refreshed from the botox config by SolaceVars::Sync()
// every CreateMove and paint. Keybind::IsActive() = botox key semantics (0 always, 1 hold, 2 toggle; dead while keys_blocked).

struct Keybind
{
	bool Active = false;
	bool IsActive() const { return Active; }
};

namespace Variables::Misc
{
	inline bool SafeMode = false;

	inline bool Bhop = false;
	inline Keybind BhopKey;
	inline bool AutoStrafe = false;
	inline Keybind AutoStrafeKey;
	inline bool JumpBug = false;
	inline Keybind JumpBugKey;

	inline bool EdgeBug = false;
	inline Keybind EdgeBugKey;

	// solace's old non-recode pixelsurf and no land: no donor source, always off
	inline bool PixelSurf = false;
	inline Keybind PixelSurfKey;
	inline bool NoLand = false;
	inline Keybind NoLandKey;

	inline bool PixelSurfRecode = false;
	inline Keybind PixelSurfRecodeKey;

	inline bool TextureBug = false;
	inline Keybind TextureBugKey;

	inline int PredictionTicks = 64;

	inline bool RiseBug = false;
	inline Keybind RiseBugKey;
	inline bool RiseBugVisualise = true;
	inline bool RiseBugSimple = false;
	inline int RiseBugDistance = 500;
	inline int RiseBugMinLength = 0;

	inline bool HeadSurf = false;
	inline Keybind HeadSurfKey;
	inline bool HeadSurfVisualise = true;
	inline bool HeadSurfLines = true;
	inline bool HeadSurfSimple = false;
	inline int HeadSurfDistance = 500;
	inline bool HeadSurfReverseBrake = false; // Mori "endpoint braking": off = no brake / reverse at a lip end
	inline bool HeadSurfAdvanced = false;     // Mori "advanced": head surf + texturebug seam solver race per cmd
	inline float HeadSurfAdvancedMs = 9.f;    // Mori "CPU allowance" 1 .. 50
}

namespace SolaceVars
{
	// game thread (CreateMove, paint)
	void Sync();
}
