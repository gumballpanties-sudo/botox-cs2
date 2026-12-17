#pragma once

// Pixel finder: the edges of the walls seen under the dragged line, each tried with the engines the binds ride with (game traces, no guessing from shape):
// texturebug = a fall past it that the leg surf holds, bounce = a rise past it that stops there, headsurf = the hull's top carries.

#include "../leg_surf/leg_surf_internal.h"

namespace Finder
{
	enum Kind : int { Texturebug, Bounce, Headsurf, KINDS };

	struct Dot
	{
		Kind Type = Texturebug;
		Vector3D At;            // on the wall's face, at the edge
		bool Ducked = false;    // held only ducked
		bool HeadLine = false;  // the hull's top does it, not the feet
		float From = 0.f, To = 0.f;   // how far along the wall it goes on (Along)
		Vector3D A, B;
	};

	class Scan
	{
	public:
		// eye: sees the spots; point: on the wall; normal: out of it, level; lowest / highest: the edges looked for
		void Start(const Vector3D& eye, const Vector3D& point, const Vector3D& normal, float lowest, float highest, const bool kinds[KINDS], bool lengths);
		// game thread, about `ms` of work. False: done (or stopped)
		bool Step(double ms);
		void Stop() { Stage = Idle; }
		bool Busy() const { return Stage != Idle; }
		float Progress() const;

		std::vector<Dot> Dots;
		int Sims = 0;
		double SpentMs = 0.0;
		int EdgeCount() const { return static_cast<int>(Edges.size()); }
		int ColumnCount() const { return static_cast<int>(Columns.size()); }

	private:
		enum { Idle, Look, Rows, Tries, Lengths } Stage = Idle;

		// one wall the line runs over: a long line meets nearer and farther ones, turned other ways
		struct Column
		{
			Vector3D Point, Normal;
			float Lowest = 0.f, Highest = 0.f;
		};
		// an edge where the column's line meets it: the height, how far out of Point's plane, its slope along the wall
		struct Edge
		{
			float Z = 0.f, Depth = 0.f, Slope = 0.f;
			bool Exact = false;    // Depth from the mesh, not a trace
			bool Done[KINDS] = {};
			bool Dead[KINDS][2] = {};   // nothing held standing: feet line, head line
			size_t Wall = 0;            // its column
		};
		struct Row
		{
			bool Hit = false;
			float Depth = 0.f;
		};
		struct Recipe
		{
			Kind Type = Texturebug;
			bool Head = false, Ducked = false;
		};

		void Use(size_t column);
		bool LookAlong(double until);
		Row ReadRow(float z) const;
		void AddEdge(float z, float depth, float slope, bool exact);
		void MeshEdges(float z);
		bool RowEdges(double until);
		float HeightAt(const Edge& e, float along) const { return e.Z + e.Slope * along; }
		// the height the hull meets it at: a side flat on the wall spans 32 u of a slanted edge, a corner only its own place
		float LineAt(const Edge& e, float along, bool head) const { return HeightAt(e, along) + (Flat ? (head ? -16.f : 16.f) * std::fabs(e.Slope) : 0.f); }
		Vector3D HullAt(const Edge& e, float along, const Recipe& r, float gap) const;
		bool InSight(const Vector3D& from, const Edge& e, float along, const Recipe& r) const;
		bool Reachable(const Edge& e, float along, const Recipe& r, float* depth = nullptr) const;
		bool Place(const Edge& e, float along, float originZ, float gap, float into, int way, float vz, bool ducked, LegSurf::Body& out) const;
		static int TryCount(const Recipe& r);
		bool GiveUp(const Edge& e, const Recipe& r) const;
		// a fall goes one tick a call: Running until it is decided
		bool Try(const Edge& e, float along, const Recipe& r, int index);
		bool Fall(const Edge& e, float along, const Recipe& r, int index);
		bool Rise(const Edge& e, float along, const Recipe& r, int index);
		void NextLength();

		LegSurf::World W;
		std::vector<Column> Columns;   // [0] the aimed wall, over the whole line
		size_t ColumnAt = 0;
		float LookZ = 0.f;
		// the column in use
		Vector3D Eye, Point, Normal, Along;
		float Support = 16.f, Lowest = 0.f, Highest = 0.f;
		float Contact = 0.f;    // the hull's touching corner from its middle, along the wall
		bool Flat = true;       // a wall on the axes: the whole side touches
		bool Wanted[KINDS] = {}, WantLengths = false;
		std::vector<Edge> Edges;
		// rows
		float MeshZ = 0.f;
		int RowAt = 0;
		Row LastRow;
		float LastStep = 0.f;
		// tries
		size_t EdgeAt = 0;
		int RecipeAt = 0, TryAt = -1;
		bool Running = false, Rode = false;   // Rode: a fall at this edge stayed on it for a tick
		LegSurf::Body Faller;
		int Ticks = 0, Held = 0;
		// lengths
		struct Hit
		{
			size_t At = 0;
			Recipe R;
			int Index = 0;
		};
		std::vector<Hit> Hits;
		size_t HitAt = 0;
		int Way = 0;
		float Good = 0.f, Bad = 0.f, Probe = 0.f;
		bool Blocked = false;   // Bad: the hull does not get there
	};
}
