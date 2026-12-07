#pragma once

#include "movement_internal.h"

namespace MovementInternal
{
	extern bool WallSurfActive;
	extern bool WallSurfHeadMode;

	void WallSurf( CUserCmd* pCommand, const PreState& pre );
	bool WriteWallSurf( CUserCmd* pCommand );
	void DrawWallSurf( );
	void ResetWallSurf( );
}
