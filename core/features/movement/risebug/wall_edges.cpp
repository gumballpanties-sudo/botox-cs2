#include "wall_edges.h"
#include "../shared/physics_mesh.h"

using namespace TrickCore;
using namespace PhysicsMesh;

namespace
{
	using namespace WallEdges;

	constexpr float STAND_TOP = 72.f;
	constexpr float DUCK_TOP = 54.f;
	constexpr float HALF_WIDTH = 16.f;

	constexpr float COLLECT_FLAT = 640.f;       // how far along a wall its edges are read (farther with a longer render distance)
	constexpr float COLLECT_UP = 320.f;
	constexpr float RECOLLECT = 320.f;          // moved this far: read again
	constexpr float TEST_REACH = 260.f;         // edges farther away than this are tried later
	constexpr float SCAN_REACH = 256.f;
	constexpr size_t MAX_EDGES = 384;           // of one wall
	constexpr size_t MAX_WALLS = 96;
	constexpr ULONGLONG WALL_LIFE = 6000;       // ms without seeing it
	constexpr int SAMPLES = 40;                 // traces of one try of a piece ...
	constexpr int SAMPLES_MORE = 140;           // ... of an edge that is known to carry somewhere
	constexpr int COARSE = 4;                   // every fourth piece first
	constexpr float FINE_REACH = 224.f;         // the others of an edge that carried at none of those, when they are this near
	constexpr double TEST_BUDGET_MS = 0.6;      // a command
	constexpr double FINE_BUDGET_MS = 0.2;      // ... of those that hardly ever carry

	struct Wall
	{
		uintptr_t Mesh = 0;
		Vector3D Normal;
		double Face = 0.0;
		Vector3D Centre;                        // where it was read from
		ULONGLONG Seen = 0;
		std::vector<Edge> Edges;
	};

	struct Line
	{
		Vector3D From;
		Vector3D To;
		bool Ducked = false;
		bool Reachable = false;
	};

	// a piece that still has to be tried
	struct Pending
	{
		float Distance = 0.f;
		int Wall = 0;
		int Edge = 0;
		int Piece = 0;
		bool Ducked = false;
		bool Fine = false;
	};

	std::vector<Wall> Walls;
	uint32_t WallsVersion = 1;                  // another one: the indices of the queue are stale
	std::vector<Pending> Queue;                 // the nearest last
	uint32_t QueueVersion = 0;
	ULONGLONG QueueTime = 0;
	uint32_t ScanStep = 0;
	float GroundZ = 0.f;
	bool HaveGround = false;
	ULONGLONG LogTime = 0;
	ULONGLONG LinesTime = 0;
	size_t LoggedCarrying = 0;

	SRWLOCK LinesLock = SRWLOCK_INIT;
	std::vector<Line> Lines;

	// how far the lines go (the slider)
	float Distance()
	{
		return static_cast<float>(std::clamp(Variables::Misc::RiseBugDistance, 100, 2000));
	}

	// the shortest stretch that counts (the slider)
	float LeastLength()
	{
		return static_cast<float>(std::clamp(Variables::Misc::RiseBugMinLength, 0, 1000));
	}

	// how far it carries in one go from a piece on, down and up, over the edges that continue it as well
	float StretchLength(const Wall& wall, int index, int piece, bool ducked)
	{
		const Edge& edge = wall.Edges[index];
		int first = std::clamp(piece, 0, edge.Pieces - 1);
		while (first < edge.Pieces && !edge.Good(first, ducked))
			++first;
		if (first >= edge.Pieces)
			return 0.f;

		int last = first;
		while (edge.Good(first - 1, ducked))
			--first;
		while (edge.Good(last + 1, ducked))
			++last;

		float length = (std::min)(static_cast<float>(last + 1) * PIECE, edge.Length) - static_cast<float>(first) * PIECE;

		const Edge* pAt = &edge;
		for (int i = 0; i < 16 && last == pAt->Pieces - 1 && pAt->Above >= 0; ++i)
		{
			pAt = &wall.Edges[pAt->Above];
			last = -1;
			while (pAt->Good(last + 1, ducked))
				++last;
			length += (std::min)(static_cast<float>(last + 1) * PIECE, pAt->Length);
		}

		pAt = &edge;
		for (int i = 0; i < 16 && first == 0 && pAt->Below >= 0; ++i)
		{
			pAt = &wall.Edges[pAt->Below];
			first = pAt->Pieces;
			while (pAt->Good(first - 1, ducked))
				--first;
			length += pAt->Length - (std::min)(static_cast<float>(first) * PIECE, pAt->Length);
		}

		return length;
	}

	// the edges of one triangle of the wall
	void AddEdges(Wall& wall, const Vector3D corners[3], int triangle)
	{
		Vector3D normal = Cross(Sub(corners[1], corners[0]), Sub(corners[2], corners[0]));
		const float size = Length(normal);
		if (size < 0.001f)
			return;

		normal = Vector3D(normal.x / size, normal.y / size, normal.z / size);
		if (Dot(normal, wall.Normal) < 0.999f)
			return;

		for (int i = 0; i < 3; ++i)
			if (std::fabs(static_cast<double>(wall.Normal.x) * corners[i].x + static_cast<double>(wall.Normal.y) * corners[i].y - wall.Face) > 0.05)
				return;

		for (int i = 0; i < 3 && wall.Edges.size() < MAX_EDGES; ++i)
		{
			Vector3D a = corners[i], b = corners[(i + 1) % 3];
			const Vector3D third = corners[(i + 2) % 3];
			if (b.z < a.z)
				std::swap(a, b);

			Vector3D dir = Sub(b, a);
			const float length = Length(dir);
			if (length < PIECE)
				continue;

			dir = Vector3D(dir.x / length, dir.y / length, dir.z / length);

			// nearly level does not lift, steeper than about 63 degrees the air acceleration cannot climb
			if (dir.z < 0.02f || dir.z > 0.89f)
				continue;

			Vector3D out = Cross(dir, wall.Normal);
			const float outLength = Length(out);
			out = Vector3D(out.x / outLength, out.y / outLength, out.z / outLength);
			if (Dot(out, Sub(third, a)) > 0.f)
				out = Vector3D(-out.x, -out.y, -out.z);

			// the triangle has to be above the edge
			if (out.z > -0.05f)
				continue;

			const float flat = std::hypot(dir.x, dir.y);

			Edge edge;
			edge.A = a;
			edge.B = b;
			edge.Dir = dir;
			edge.Out = out;
			edge.Along = Vector3D(dir.x / flat, dir.y / flat, 0.f);
			edge.Normal = wall.Normal;
			edge.Length = length;
			edge.Triangle = triangle;
			edge.Pieces = std::clamp(static_cast<int>(std::ceil(length / PIECE)), 1, 1024);
			edge.Standing.assign(edge.Pieces, Untested);
			edge.Ducked.assign(edge.Pieces, Untested);

			// the corner furthest inside: at the wall, at the rear, at the top
			if (std::fabs(wall.Normal.x) < 0.001f || std::fabs(wall.Normal.y) < 0.001f)
				edge.Corner = Vector3D((-wall.Normal.x - edge.Along.x) * HALF_WIDTH, (-wall.Normal.y - edge.Along.y) * HALF_WIDTH, 0.f);
			else
				edge.Corner = Vector3D(wall.Normal.x > 0.f ? -HALF_WIDTH : HALF_WIDTH, wall.Normal.y > 0.f ? -HALF_WIDTH : HALF_WIDTH, 0.f);

			wall.Edges.push_back(edge);
		}
	}

	// the wall's triangles around its centre, through the mesh's tree
	void Collect(Wall& wall)
	{
		wall.Edges.clear();

		// the part of the plane
		const Vector3D along(-wall.Normal.y, wall.Normal.x, 0.f);
		const double off = wall.Face - (static_cast<double>(wall.Normal.x) * wall.Centre.x + static_cast<double>(wall.Normal.y) * wall.Centre.y);
		const Vector3D middle = Add(wall.Centre, wall.Normal, static_cast<float>(off));
		Vector3D lowest, highest;
		const float flat = (std::max)(COLLECT_FLAT, Distance() + 160.f);
		const float up = (std::max)(COLLECT_UP, (std::min)(Distance(), 700.f));
		lowest.x = middle.x - std::fabs(along.x) * flat - 0.2f;
		lowest.y = middle.y - std::fabs(along.y) * flat - 0.2f;
		lowest.z = middle.z - up;
		highest.x = middle.x + std::fabs(along.x) * flat + 0.2f;
		highest.y = middle.y + std::fabs(along.y) * flat + 0.2f;
		highest.z = middle.z + up;

		ForTriangles(wall.Mesh, lowest, highest, [&](int triangle, const Vector3D corners[3]) -> bool
			{
				AddEdges(wall, corners, triangle);
				return wall.Edges.size() < MAX_EDGES;
			});

		// which goes on with which
		for (size_t i = 0; i < wall.Edges.size(); ++i)
		{
			for (size_t k = 0; k < wall.Edges.size(); ++k)
			{
				Edge& low = wall.Edges[i];
				Edge& high = wall.Edges[k];
				if (i != k && low.Above < 0 && high.Below < 0 && Length(Sub(low.B, high.A)) < 0.5f && Dot(low.Along, high.Along) > 0.9f && std::fabs(low.Dir.z - high.Dir.z) < 0.35f)
				{
					low.Above = static_cast<int>(k);
					high.Below = static_cast<int>(i);
				}
			}
		}
	}

	// ---- the tries ----

	double Milliseconds()
	{
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	float Part(float value)
	{
		return value - std::floor(value);
	}

	// Puts the corner just inside the triangle above a piece and moves it over the edge and through the face, many times with
	// slightly different depths: whether the plane comes back as the edge's (it points into the wall then) hangs on the last
	// bits of the numbers, about one in ten of the tries gives it where the trace comes to that triangle first.
	uint8_t TryPiece(const Edge& edge, int piece, bool ducked, int samples)
	{
		const float top = ducked ? DUCK_TOP : STAND_TOP;
		const Vector3D mins(-HALF_WIDTH, -HALF_WIDTH, 0.f);
		const Vector3D maxs(HALF_WIDTH, HALF_WIDTH, top);

		const float at = (std::min)((static_cast<float>(piece) + 0.5f) * PIECE, edge.Length - 0.5f);
		const Vector3D point = Add(edge.A, edge.Dir, at);
		const Vector3D corner = Add(point, edge.Out, -0.05f);

		// another face a hair in front of this triangle: the hull never comes within its 1/32
		{
			const Vector3D touching(corner.x - edge.Corner.x, corner.y - edge.Corner.y, corner.z - top);
			const Vector3D from = Add(touching, edge.Normal, 0.25f);
			const Vector3D to = Add(touching, edge.Normal, -0.25f);
			CGameTrace trace{};
			TraceHull("risebug edge", from, to, mins, maxs, trace);
			if (!StartSolid(trace) && trace.Fraction < 1.f && 0.25f - 0.5f * trace.Fraction - 0.03125f > 0.0025f && 0.25f - 0.5f * trace.Fraction < 0.2f)
				return No;
		}

		for (int i = 0; i < samples; ++i)
		{
			const float gap = 0.0274f + 0.003f * Part(static_cast<float>(i) * 0.7548777f);
			const float factor = 1.01f + 4.f * Part(static_cast<float>(i) * 0.6180340f);

			Vector3D start(corner.x - edge.Corner.x, corner.y - edge.Corner.y, corner.z - top);
			start = Add(start, edge.Normal, gap);

			Vector3D end = Add(start, edge.Dir, 0.35f);
			end = Add(end, edge.Out, 0.3f);
			end = Add(end, edge.Normal, -gap * factor);

			CGameTrace trace{};
			TraceHull("risebug edge", start, end, mins, maxs, trace);
			if (StartSolid(trace))
				return Blocked;

			if (trace.Fraction < 1.f && Dot(trace.Normal, edge.Normal) < -0.5f)
				return Carries;
		}

		return No;
	}

	// the pieces that are tried first: every fourth one (all of a short edge)
	bool IsCoarse(const Edge& edge, int piece)
	{
		return edge.Pieces <= COARSE || piece % COARSE == COARSE / 2;
	}

	void BuildQueue(const Vector3D& origin)
	{
		Queue.clear();
		QueueVersion = WallsVersion;
		QueueTime = GetTickCount64();

		for (size_t w = 0; w < Walls.size(); ++w)
		{
			for (size_t e = 0; e < Walls[w].Edges.size(); ++e)
			{
				const Edge& edge = Walls[w].Edges[e];
				for (int ducked = 0; ducked < 2; ++ducked)
				{
					const std::vector<uint8_t>& states = edge.States(ducked != 0);
					const bool carries = edge.Any(ducked != 0);
					const float top = ducked ? DUCK_TOP : STAND_TOP;

					for (int piece = 0; piece < edge.Pieces; ++piece)
					{
						if (states[piece] != Untested)
							continue;

						const Vector3D point = Add(edge.A, edge.Dir, (static_cast<float>(piece) + 0.5f) * PIECE);
						const float dx = point.x - origin.x, dy = point.y - origin.y, dz = point.z - top - origin.z;

						Pending pending;
						pending.Distance = dx * dx + dy * dy + dz * dz;
						const float reach = (std::max)(TEST_REACH, Distance());
						if (pending.Distance > reach * reach)
							continue;

						// a short stretch may be between the first places: those near the player last of all
						if (!carries && !IsCoarse(edge, piece))
						{
							if (pending.Distance > FINE_REACH * FINE_REACH)
								continue;
							pending.Distance += 190.f * 190.f;
							pending.Fine = true;
						}

						// first the coarse ones all around, the ducked ones after the standing ones
						if (!IsCoarse(edge, piece))
							pending.Distance += 96.f * 96.f;
						if (ducked)
							pending.Distance += 64.f * 64.f;

						pending.Wall = static_cast<int>(w);
						pending.Edge = static_cast<int>(e);
						pending.Piece = piece;
						pending.Ducked = ducked != 0;
						Queue.push_back(pending);
					}
				}
			}
		}

		std::sort(Queue.begin(), Queue.end(), [](const Pending& a, const Pending& b) { return a.Distance > b.Distance; });
	}

	void TestEdges(const Vector3D& origin)
	{
		const ULONGLONG age = GetTickCount64() - QueueTime;
		if (QueueVersion != WallsVersion || (Queue.empty() && age > 200) || age > 800)
			BuildQueue(origin);

		const double began = Milliseconds();
		while (!Queue.empty() && Milliseconds() < began + TEST_BUDGET_MS)
		{
			const Pending pending = Queue.back();
			if (pending.Fine && Milliseconds() > began + FINE_BUDGET_MS)
				break;
			Queue.pop_back();

			Edge& edge = Walls[pending.Wall].Edges[pending.Edge];
			std::vector<uint8_t>& states = edge.States(pending.Ducked);
			if (states[pending.Piece] != Untested)
				continue;

			const bool carries = edge.Any(pending.Ducked);
			states[pending.Piece] = TryPiece(edge, pending.Piece, pending.Ducked, carries ? SAMPLES_MORE : SAMPLES);
			// now the rest of it is worth a look, and those before that had only a few tries get more
			if (states[pending.Piece] == Carries && !carries)
			{
				for (uint8_t& state : states)
					if (state == No)
						state = Untested;
				QueueTime = 0;
			}
		}
	}

	// ---- the lines ----

	// where the player's feet are with the corner on the edge, on the wall
	Vector3D FeetOn(const Edge& edge, float at, float top)
	{
		Vector3D point = Add(edge.A, edge.Dir, at);
		point.x -= edge.Corner.x;
		point.y -= edge.Corner.y;
		point.z -= top;

		// from the middle of the hull to the wall
		return Add(point, edge.Normal, 0.4f + edge.Corner.x * edge.Normal.x + edge.Corner.y * edge.Normal.y);
	}

	constexpr int SEEN_PIECES = 4;              // of a line, looked at with one trace

	void BuildLines(const Vector3D& origin)
	{
		const Vector3D eye(origin.x, origin.y, origin.z + 62.f);
		std::vector<Line> lines;
		size_t carrying = 0;

		for (const Wall& wall : Walls)
		{
			for (size_t index = 0; index < wall.Edges.size(); ++index)
			{
				const Edge& edge = wall.Edges[index];
				for (int ducked = 0; ducked < 2; ++ducked)
				{
					const float top = ducked ? DUCK_TOP : STAND_TOP;
					const auto carries = [&](int at) { return edge.States(ducked != 0)[at] != Untested && edge.Good(at, ducked != 0); };

					for (int piece = 0; piece < edge.Pieces;)
					{
						if (!carries(piece))
						{
							++piece;
							continue;
						}

						const int first = piece;
						bool reachable = false;
						while (piece < edge.Pieces && carries(piece))
						{
							// some of it is reached by a jump from where the player last stood: then all of it is
							const float feet = FeetOn(edge, (static_cast<float>(piece) + 0.5f) * PIECE, top).z;
							reachable = reachable || (HaveGround && feet > GroundZ - 2.f && feet < GroundZ + (ducked ? 64.f : 57.f));
							++piece;
						}

						if (StretchLength(wall, static_cast<int>(index), first, ducked != 0) < LeastLength())
							continue;

						++carrying;

						// the simple picture: one line, the ducked one only where nothing else is
						if (Variables::Misc::RiseBugSimple && ducked && edge.Good(first, false) && edge.States(false)[first] != Untested)
							continue;

						// the parts of it that can be seen and are near enough
						bool open = false;
						Line line;
						line.Ducked = ducked != 0;
						line.Reachable = reachable;
						for (int part = first; part < piece; part += SEEN_PIECES)
						{
							const int end = (std::min)(part + SEEN_PIECES, piece);
							const Vector3D from = FeetOn(edge, static_cast<float>(part) * PIECE, top);
							const Vector3D to = FeetOn(edge, (std::min)(static_cast<float>(end) * PIECE, edge.Length), top);
							const Vector3D middle((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f, (from.z + to.z) * 0.5f);
							const bool shown = Length(Sub(middle, origin)) < Distance() && SeenFrom(eye, middle, 1.5f);
							if (shown && !open)
								line.From = from;
							if (shown)
								line.To = to;
							if (open && !shown)
								lines.push_back(line);
							open = shown;
						}
						if (open)
							lines.push_back(line);
					}
				}
			}
		}

		if (carrying != LoggedCarrying && GetTickCount64() - LogTime > 2000)
		{
			LogTime = GetTickCount64();
			LoggedCarrying = carrying;

			size_t edges = 0;
			for (const Wall& wall : Walls)
				edges += wall.Edges.size();
			MESSAGE_INFO("[risebug] %zu walls around you with %zu slanted edges, %zu stretches of them carry you up (the lines)", Walls.size(), edges, carrying);
		}

		AcquireSRWLockExclusive(&LinesLock);
		Lines.swap(lines);
		ReleaseSRWLockExclusive(&LinesLock);
	}

	// a wall that was hit: known already, or read now
	void Note(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, float half, const Vector3D& origin)
	{
		if (!ValidHit(hit) || hit.Fraction <= 0.f || std::fabs(hit.Normal.z) > 0.01f)
			return;

		const uintptr_t mesh = MeshOf(hit);
		if (!mesh)
			return;

		float nx = hit.Normal.x, ny = hit.Normal.y;
		const float flat = std::hypot(nx, ny);
		if (flat < 0.9f)
			return;

		nx /= flat;
		ny /= flat;
		SnapAxis(nx, ny);

		// the box stopped 1/32 in front of the face with the corner that is nearest to it
		const double reach = 0.03125 + static_cast<double>(std::fabs(nx) + std::fabs(ny)) * half;
		const double x = static_cast<double>(start.x) + (static_cast<double>(end.x) - start.x) * hit.Fraction;
		const double y = static_cast<double>(start.y) + (static_cast<double>(end.y) - start.y) * hit.Fraction;
		const double face = static_cast<double>(nx) * x + static_cast<double>(ny) * y - reach;
		const ULONGLONG now = GetTickCount64();

		for (Wall& wall : Walls)
		{
			if (wall.Mesh != mesh || wall.Normal.x * nx + wall.Normal.y * ny < 0.9999f || std::fabs(wall.Face - face) > 0.1)
				continue;

			wall.Seen = now;
			if (Length(Sub(wall.Centre, origin)) > RECOLLECT)
			{
				wall.Centre = origin;
				Collect(wall);
				++WallsVersion;
			}
			return;
		}

		if (Walls.size() >= MAX_WALLS)
		{
			size_t oldest = 0;
			for (size_t i = 1; i < Walls.size(); ++i)
				if (Walls[i].Seen < Walls[oldest].Seen)
					oldest = i;
			Walls.erase(Walls.begin() + oldest);
		}

		Wall wall;
		wall.Mesh = mesh;
		wall.Normal = Vector3D(nx, ny, 0.f);
		wall.Face = face;
		wall.Centre = origin;
		wall.Seen = now;

		Collect(wall);
		Walls.push_back(std::move(wall));
		++WallsVersion;
	}
}

namespace WallEdges
{
	bool Edge::Good(int piece, bool ducked) const
	{
		const std::vector<uint8_t>& states = States(ducked);
		if (piece < 0 || piece >= Pieces)
			return false;
		if (states[piece] == Carries || states[piece] == Untested)
			return true;
		return states[piece] == No && piece > 0 && piece + 1 < Pieces && states[piece - 1] == Carries && states[piece + 1] == Carries;
	}

	bool Edge::Any(bool ducked) const
	{
		for (uint8_t state : States(ducked))
			if (state == Carries)
				return true;
		return false;
	}

	void Edge::Range(double position, bool ducked, double& from, double& to) const
	{
		const std::vector<uint8_t>& states = States(ducked);

		// the first good place from there on
		int first = PieceAt(position);
		while (first < Pieces && (!Good(first, ducked) || states[first] == Untested))
			++first;
		if (first >= Pieces)
		{
			from = to = 0.0;
			return;
		}

		int last = first;
		while (Good(first - 1, ducked))
			--first;
		while (Good(last + 1, ducked))
			++last;

		from = static_cast<double>(first) * PIECE;
		to = (std::min)(static_cast<double>(last + 1) * PIECE, static_cast<double>(Length));
	}

	void Reset()
	{
		Walls.clear();
		++WallsVersion;
		AcquireSRWLockExclusive(&LinesLock);
		Lines.clear();
		ReleaseSRWLockExclusive(&LinesLock);
	}

	void See(const CGameTrace& hit, const Vector3D& start, const Vector3D& end, const Vector3D& origin)
	{
		Note(hit, start, end, HALF_WIDTH, origin);
	}

	void Update(const Vector3D& origin, bool onGround)
	{
		if (!Finite(origin))
			return;

		if (onGround)
		{
			GroundZ = origin.z;
			HaveGround = true;
		}

		const ULONGLONG now = GetTickCount64();
		for (size_t i = 0; i < Walls.size();)
		{
			if (now - Walls[i].Seen > WALL_LIFE)
			{
				Walls.erase(Walls.begin() + i);
				++WallsVersion;
			}
			else
				++i;
		}

		// three rays of the scan: 16 directions, at the feet, the middle and the head
		const Vector3D boxMin(-2.f, -2.f, -2.f), boxMax(2.f, 2.f, 2.f);
		const float heights[3] = { 10.f, 40.f, 100.f };
		for (float height : heights)
		{
			// 32 directions: far away 16 miss too much
			const float angle = static_cast<float>(ScanStep % 32) * 11.25f * DEG_TO_RAD;
			const Vector3D start(origin.x, origin.y, origin.z + height);
			const float far_ = (std::max)(SCAN_REACH, Distance());
			const Vector3D end(start.x + cosf(angle) * far_, start.y + sinf(angle) * far_, start.z);

			CGameTrace trace{};
			TraceHull("risebug walls", start, end, boxMin, boxMax, trace);
			Note(trace, start, end, 2.f, origin);
		}
		++ScanStep;

		TestEdges(origin);

		if (now - LinesTime > 100)
		{
			LinesTime = now;
			BuildLines(origin);
		}
	}

	void Find(float normalX, float normalY, double face, const Vector3D& origin, float top, std::vector<Rail>& rails, bool all)
	{
		rails.clear();
		const bool ducked = top < 63.f;

		for (const Wall& wall : Walls)
		{
			if (wall.Normal.x * normalX + wall.Normal.y * normalY < 0.9995f || std::fabs(wall.Face - face) > 0.1)
				continue;

			for (size_t index = 0; index < wall.Edges.size(); ++index)
			{
				const Edge& edge = wall.Edges[index];
				const double x = static_cast<double>(origin.x) + edge.Corner.x - edge.A.x;
				const double y = static_cast<double>(origin.y) + edge.Corner.y - edge.A.y;
				const double z = static_cast<double>(origin.z) + top - edge.A.z;

				Rail rail;
				rail.pEdge = &edge;
				rail.Inside = -(x * edge.Out.x + y * edge.Out.y + z * edge.Out.z);
				rail.Position = x * edge.Dir.x + y * edge.Dir.y + z * edge.Dir.z;

				if (rail.Inside < -64.0 || rail.Inside > 96.0 || rail.Position < -96.0 || rail.Position > edge.Length + 4.0)
					continue;

				// on the edge and known not to carry there, or nothing ahead on it carries
				if (rail.Position >= 0.0 && rail.Inside >= -0.03 && rail.Inside < 8.0)
				{
					// (a climb goes on over a piece or two nothing was found at)
					const int piece = edge.PieceAt(rail.Position);
					bool good = edge.Good(piece, ducked);
					for (int off = 1; off <= 3 && all && !good; ++off)
						good = edge.Good(piece - off, ducked) || edge.Good(piece + off, ducked);
					if (!good)
						continue;
				}
				else if (!edge.Any(ducked))
					continue;

				if (!all && StretchLength(wall, static_cast<int>(index), edge.PieceAt(rail.Position), ducked) < LeastLength())
					continue;

				rails.push_back(rail);
			}
		}

		std::sort(rails.begin(), rails.end(), [](const Rail& a, const Rail& b) { return a.Inside < b.Inside; });
	}

	bool Coming(const Vector3D& origin, const Vector3D& velocity, float top, float gravity, float& normalX, float& normalY, double& face)
	{
		constexpr int TICKS = 32;
		const bool ducked = top < 63.f;
		double best = 1e9;

		for (const Wall& wall : Walls)
		{
			const double reach = 16.0 * (std::fabs(static_cast<double>(wall.Normal.x)) + std::fabs(static_cast<double>(wall.Normal.y)));
			const double gap = static_cast<double>(wall.Normal.x) * origin.x + static_cast<double>(wall.Normal.y) * origin.y - wall.Face - reach;
			if (gap < -0.02 || gap > 8.0)
				continue;

			for (size_t index = 0; index < wall.Edges.size(); ++index)
			{
				const Edge& edge = wall.Edges[index];
				if (!edge.Any(ducked))
					continue;

				const double x = static_cast<double>(origin.x) + edge.Corner.x - edge.A.x;
				const double y = static_cast<double>(origin.y) + edge.Corner.y - edge.A.y;
				const double z = static_cast<double>(origin.z) + top - edge.A.z;
				double inside = -(x * edge.Out.x + y * edge.Out.y + z * edge.Out.z);
				double position = x * edge.Dir.x + y * edge.Dir.y + z * edge.Dir.z;
				if (inside < -64.0 || inside > 64.0 || position < -96.0 || position > edge.Length + 32.0)
					continue;

				// its speed along the wall and up, the one across taken off on the way
				const double along = static_cast<double>(velocity.x) * edge.Along.x + static_cast<double>(velocity.y) * edge.Along.y;
				const double outAlong = static_cast<double>(edge.Along.x) * edge.Out.x + static_cast<double>(edge.Along.y) * edge.Out.y;
				const double dirAlong = static_cast<double>(edge.Along.x) * edge.Dir.x + static_cast<double>(edge.Along.y) * edge.Dir.y;
				double up = velocity.z;

				for (int tick = 1; tick <= TICKS; ++tick)
				{
					const double before = inside;
					up -= gravity * TICK_F;
					const double rise = (up + gravity * TICK_F * 0.5) * TICK_F;
					inside -= along * TICK_F * outAlong + rise * edge.Out.z;
					position += along * TICK_F * dirAlong + rise * edge.Dir.z;
					if (!(before >= 0.0 && inside < 0.0))
						continue;

					const int piece = static_cast<int>(std::floor(position / PIECE));
					if (position >= -1.0 && position <= edge.Length + 1.0 && edge.Good(std::clamp(piece, 0, edge.Pieces - 1), ducked) &&
						edge.States(ducked)[std::clamp(piece, 0, edge.Pieces - 1)] != Untested && gap < 0.05 + 0.36 * tick &&
						StretchLength(wall, static_cast<int>(index), std::clamp(piece, 0, edge.Pieces - 1), ducked) >= LeastLength())
					{
						const double cost = tick + gap * 2.0;
						if (cost < best)
						{
							best = cost;
							normalX = wall.Normal.x;
							normalY = wall.Normal.y;
							face = wall.Face + reach;
						}
					}
					break;
				}
			}
		}

		return best < 1e8;
	}

	void Draw()
	{
		std::vector<Line> lines;
		AcquireSRWLockShared(&LinesLock);
		lines = Lines;
		ReleaseSRWLockShared(&LinesLock);

		for (const Line& line : lines)
		{
			const bool simple = Variables::Misc::RiseBugSimple;
			Colors color = simple ? Colors(255, 255, 255, 255) : line.Ducked ? Colors(90, 170, 255, 255) : Colors(91, 214, 128, 255);
			if (!line.Reachable)
				color.a = 80;

			// in short pieces: one that leaves the screen does not take the rest with it
			const Vector3D delta = Sub(line.To, line.From);
			const float length = Length(delta);
			if (length < 0.1f)
				continue;

			const int pieces = std::clamp(static_cast<int>(length / 16.f) + 1, 1, 64);
			for (int i = 0; i < pieces; ++i)
			{
				const Vector3D a = Add(line.From, delta, static_cast<float>(i) / static_cast<float>(pieces));
				const Vector3D b = Add(line.From, delta, static_cast<float>(i + 1) / static_cast<float>(pieces));
				if (simple)
					DrawPlainLine(a, b, color, 1.5f);
				else
					DrawWorldLine(a, b, color, line.Reachable ? 3.f : 1.5f);
			}

			// the way up
			if (!simple && line.Reachable && length > 1.f)
				DrawWorldArrow(Add(line.From, delta, 0.5f), Vector3D(delta.x / length, delta.y / length, delta.z / length), (std::min)(16.f, length * 0.5f), color);
		}
	}
}
