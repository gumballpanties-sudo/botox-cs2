#pragma once

// Corner stuck: hang in the air at a wall's outer corner, mid-wall, no floor under the feet (lab 12-14, docs\corner_stuck.md).
// Hull pressed a whole tick into a convex vertical corner: bump 1 clips on a face, bump 2 meets the corner edge within 1/32 with the
// cast's slanted edge normal, that clip turns the flat speed back and dot(v, primal) <= 0 (client TryPlayerMove 0x1808e9528) zeroes
// the move with its late halves -> the tick ends where it began, v = 0, airborne; same press next tick, same again.

#include "../leg_surf/leg_surf_internal.h"

#include <vector>

namespace CornerStuck
{
	constexpr int YAWS = 61;          // the press yaws tried: "toward the corner" -90 .. +90 every 3 deg
	constexpr float YAW_STEP = 3.f;
	constexpr int COMMIT_TICKS = 4;   // a commit keeps one press at most this many ticks before the hold (8: the live budget starved)
	constexpr float COMMIT_NEAR = 0.5f; // commit ends this close to the corner get the hold fan
	constexpr int LENGTHS[] = { 2, 4, 8, 16, 32, 48 };  // on the corner, no hold: these press lengths (N/64 tick) too
	constexpr float SNAP = 4.f;       // magnet: hull edge this close to the corner edge -> small steps onto the pocket
	constexpr size_t LOOK_K = 16;
	constexpr int LOOK_STRIDE = 2;
	constexpr int HOLD_DEPTH = 8;     // hold pick: ticks the same press must keep holding to end the search (deepest wins)
	constexpr float GLUE_NEAR = 1.f;  // this close the steer scores a press by its end + where one coast tick after puts the hull
	constexpr float RISE_RANGE = 20.f; // rising (a jump): the steer reaches this far whatever the steer range
	constexpr float HOLD_NEAR = 1.f;  // holds only with the hull's edge this close to the corner's (live: a pin 17 u off "held")

	struct Corner
	{
		Vector3D P;                   // the edge's foot (x, y; z = its lowest)
		float NAx = 0.f, NAy = 0.f;   // the two faces' flat outward normals
		float NBx = 0.f, NBy = 0.f;
		float ZLo = 0.f, ZHi = 0.f;
		float Bx = 0.f, By = 0.f;     // out of the corner (between the normals)
		float Vx = 0.f, Vy = 0.f;     // from the hull's middle to its vertical edge that meets the corner
		float Dist = 0.f;             // hull edge to corner edge (2D) when found
		bool Blocked = false;         // the hull does not fit in its pocket at this height (sorted last)
	};

	enum class Kind : int { None = 0, Hold = 1, Commit = 2, Snap = 3 };

	// the last cmd's press, for the quick hold
	struct Hint
	{
		bool Valid = false;
		bool Held = false;            // that press held the hull
		LegSurf::Plan P;
	};

	struct Found
	{
		Kind Type = Kind::None;
		LegSurf::Plan P;
		LegSurf::TickRec Pred;
		int Window = 0;               // hold: yaws in the longest run that hold
		float WindowLo = 0.f, WindowHi = 0.f;
		float Dist = 0.f;             // commit: hull edge to corner edge where the press ends (2D)
		int Look = 0;                 // commit: fan presses that hold after it
		int Ahead = 0;                // commit: ticks of the press before the hold
		int Sims = 0;
		bool OutOfTime = false;
	};

	// posed meshes (static props) FindCorners read / left out because no face turned by the pose matched the hit normal (status log)
	inline int PosedRead = 0, PosedRejected = 0;

	// the outer corners (two vertical mesh faces on one vertical edge) whose hull-side edge is within reach and spans the hull's
	// height, nearest first, every cmd anew (lab: keeping the last one lost catches). tris = triangles read. Empty: none (meshes, posed
	// ones = static props too; hull shapes are not read)
	bool FindCorners(const LegSurf::World& w, const LegSurf::Body& b, float reach, std::vector<Corner>& out, int& tris);

	// the press that holds the hull where it is, the one that keeps holding the most ticks (last cmd's press or one within 6 deg of
	// it, else the fan's holding yaws, else on the corner a 1 deg fan; hull within HOLD_NEAR), else a commit: one press kept 1..COMMIT_TICKS ticks that ends in the
	// pocket with a hold after it, else on the corner other press lengths (time left only), else within snapRange (riseRange while rising, if wider) the press ending nearest the corner. False: none
	// (the cmd stays the user's: no steering). untilMs: AirModel::Clock() deadline, 0 = none. riseRange 0 = snapRange always (no steer option)
	bool Search(const LegSurf::World& w, const LegSurf::Body& b, const Corner& c, const Hint& hint, float snapRange, double untilMs, Found& out,
		float riseRange = RISE_RANGE);

	// the plan's tick held the hull: no ground, z bit-equal, flat move < 0.01 (speed may be left: the next tick zeroes it again)
	bool Held(const LegSurf::Body& b, const LegSurf::TickRec& r);
}
