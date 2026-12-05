#pragma once

// The lips a head surf holds on (pawsockshook's own, SOLACE_PORT.md section 12): the level lower edges of the walls around the player.
// What holds is the hull's top passing under such an edge while the command goes through the face above it, the same as the
// risebug's slanted edges (wall_edges). Read from the mesh, tried with the game's trace, drawn as lines at the edge itself.

#include "physics_mesh.h"

namespace HeadLips
{
	constexpr float PIECE = 8.f;

	enum State : uint8_t
	{
		Untested,
		No,
		Carries,
		Blocked   // no room for the hull
	};

	struct Lip
	{
		Vector3D A, B;         // the same z
		Vector3D Dir;          // along it
		Vector3D Normal;       // out of the wall
		float Length = 0.f;
		int Triangle = 0;
		unsigned GeometryParts = 1; // Mori: connected original triangle edges
		int Pieces = 0;
		std::vector<uint8_t> Standing;
		std::vector<uint8_t> Ducked;
		mutable std::vector<uint8_t> FloorStanding; // a floor under it that a jump goes from (Carries / No)
		mutable std::vector<uint8_t> FloorDucked;

		const std::vector<uint8_t>& States(bool ducked) const { return ducked ? Ducked : Standing; }
		std::vector<uint8_t>& States(bool ducked) { return ducked ? Ducked : Standing; }

		// it holds there, as far as it is known
		bool Good(int piece, bool ducked) const;
		bool Any(bool ducked) const;

		// the good part around a place along it (from >= to: none)
		void Range(double position, bool ducked, double& from, double& to) const;
	};

	// a lip of the wall the player is at
	struct Rail
	{
		const Lip* pLip = nullptr;
		double Inside = 0.0;     // how far the hull's top is above the edge (below 0: under it)
		double Position = 0.0;   // the hull's middle along it
	};

	// once a command: looks for walls and tries their lips. head: how high the head is over the ground (or was, where the player
	// last stood).
	void Update(const Vector3D& origin, bool onGround, float top);
	void Reset();

	// the wall a trace hit
	void See(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, const Vector3D& origin);

	// the lips of the wall with this normal and face (normal . a point of it), the nearest to the top first
	void Find(float normalX, float normalY, double face, const Vector3D& origin, float top, std::vector<Rail>& rails);

	// a wall with lips as Find takes it: the flat normal, where the hull's middle touches it
	struct Side
	{
		float NormalX = 0.f;
		float NormalY = 0.f;
		double Face = 0.0;
	};

	// the walls the hull is next to (a quarter of a unit) with a lip at its top that holds there
	void Near(const Vector3D& origin, float top, std::vector<Side>& sides);

	// the wall with the lip the player's top comes onto next by its fall, from up to COMING_REACH away
	constexpr double COMING_REACH = 12.0;
	bool Coming(const Vector3D& origin, const Vector3D& velocity, float top, float gravity, Side& side);

	// the lines: where a head surf can be held, never lower than the head of the player standing where he last stood. Bright: a
	// jump from there reaches it.
	void Draw();

	// for the offline test
	size_t Lines();
}
