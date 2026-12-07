#pragma once
#include "../../features.h"
#include "../../../../valve/functions/trace_manager.h"

#include <cstdint>

/* what core\features\practice ( n_practice::trace ) still uses of the old f_move framework: the game's TraceShape. game thread only */
namespace f_move
{
	/* true = hit something; clear path = false + Fraction 1. AllSolid = start solid byte +0xbb */
	bool trace_line( const Vector3D& from, const Vector3D& to, CGameTrace& out, std::uint64_t mask = MASK_PLAYERSOLID_BRUSHONLY );
}
