#pragma once

#include "../vectors/vectors.h"

// ClientModeCSNormal::OverrideView (client 0x180d004a0) writes fov +0x498, origin +0x4a0, angles +0x4b8
class CViewSetup {
public:
	PAD(0x498);
	float Fov; // 0x498
	float ViewModelFov; // 0x49c, adjacency only (ZOPA)
	Vector3D Origin; // 0x4a0
	PAD(0xC);
	Vector3D Angles; // 0x4b8
};
static_assert(offsetof(CViewSetup, Fov) == 0x498 && offsetof(CViewSetup, Origin) == 0x4a0 && offsetof(CViewSetup, Angles) == 0x4b8);
