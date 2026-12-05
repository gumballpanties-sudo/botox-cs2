#pragma once

// Where a wall can carry you up (pawsockshook's own, not solace's; found 2026-11-24 in vphysics2.dll's box against mesh
// trace 0x180245a10). See SOLACE_PORT.md section 10.
//
// The trace tests the player's box against every triangle of the wall with separating axes, all of them widened by
// 0.03125. A box that is nearer than that to the face (the risebug keeps it there), moves through the face within the
// tick and leaves the triangle ABOVE a slanted edge with its last corner before it reaches the face misses that triangle
// by less than the widening: the trace then reports the axis "movement x edge" as the plane. Together with the face the
// game slides the player along the crease of the two, which is the edge. So a slanted edge with a triangle above it is a
// rail: the box's top rear corner runs up along it.
//
// Only the first triangle the trace comes to counts (the first hit at fraction 0 stays), so most edges do nothing. Every
// edge is therefore tried with the game's own trace, in pieces, standing and ducked.

#include "solace_plan.h"

namespace WallEdges
{
	constexpr float PIECE = 4.f;

	enum State : uint8_t
	{
		Untested,
		No,      // the trace never gave the edge
		Blocked, // the box does not fit there
		Carries
	};

	struct Edge
	{
		Vector3D A;       // the lower end
		Vector3D B;       // the upper one
		Vector3D Dir;     // A -> B
		Vector3D Out;     // in the wall, out of the triangle above the edge (down and forward)
		Vector3D Along;   // flat, the way the edge goes up
		Vector3D Normal;  // the wall's
		Vector3D Corner;  // from the player's origin to the corner that rides on it, without the hull's height
		float Length = 0.f;
		int Pieces = 0;
		std::vector<uint8_t> Standing;
		std::vector<uint8_t> Ducked;
		int Triangle = 0;
		int Above = -1;   // of the same wall: the edge this one goes on with at its upper end ...
		int Below = -1;   // ... and the one it comes from

		const std::vector<uint8_t>& States(bool ducked) const { return ducked ? Ducked : Standing; }
		std::vector<uint8_t>& States(bool ducked) { return ducked ? Ducked : Standing; }

		int PieceAt(double position) const
		{
			return std::clamp(static_cast<int>(position / PIECE), 0, (std::max)(Pieces - 1, 0));
		}

		// it carries there, as far as it is known. A single piece that did not between two that do: the tries had no luck.
		bool Good(int piece, bool ducked) const;

		// some of it carries
		bool Any(bool ducked) const;

		// the good part around a place (From >= To: none)
		void Range(double position, bool ducked, double& from, double& to) const;
	};

	// an edge as the player has it now
	struct Rail
	{
		const Edge* pEdge = nullptr;
		double Inside = 0.0;   // how far the corner still is inside the triangle above (it crosses the edge at 0)
		double Position = 0.0; // the corner along the edge, from A
	};

	// Looks for walls around the player and tries their edges, a bit on every command (call once per command, in CreateMove).
	void Update(const Vector3D& origin, bool onGround);

	// a wall the player's own hull was traced against (it stays known while the risebug is on it)
	void See(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, const Vector3D& origin);

	// the edges of a wall that may carry the player, by how far the corner is inside (below 0: past or under it), a wall by its
	// flat normal and its face = normal . point of the wall (not of the player's middle in front of it). `all`: also those that are
	// shorter than the minimum length (a climb that goes on).
	void Find(float normalX, float normalY, double face, const Vector3D& origin, float top, std::vector<Rail>& rails, bool all);

	// The wall whose edge the player's corner comes onto next by its fall, the wall itself may not be at the hull yet (it begins there, or
	// is only over the edge). `face` as for Find. False: none.
	bool Coming(const Vector3D& origin, const Vector3D& velocity, float top, float gravity, float& normalX, float& normalY, double& face);

	// the lines on the walls: where the feet have to come down, with the way up
	void Draw();

	void Reset();
}
