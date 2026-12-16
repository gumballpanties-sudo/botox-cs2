#include "pixel_finder_scan.h"
#include "../head_surf/head_lips.h"

using namespace LegSurf;

namespace
{
	constexpr float CHUNK = 64.f;       // of the column, one read of the mesh
	constexpr float ACROSS = 24.f;      // edges this far in front of / behind the aimed plane
	constexpr float REACH = 512.f;      // lengths: each way
	constexpr float STRIDE = 32.f;
	constexpr float SPEED = 200.f;      // along the wall
	constexpr int HELD = 3;             // ticks on the edge that make a texturebug
	constexpr float STAND = 72.f, DUCK = 54.f;
	constexpr double SIM_MS = 7.0;      // one engine search
	constexpr double RIDE_MS = 2.0;     // then the keepers' look ahead

	// the fall that comes to the edge: vz a tick before the crossing tick, the part of that tick's drop left over the edge, the wall gap (a line
	// flush in the wall catches only from inside the skin)
	struct FallTry
	{
		float Vz, Part, Gap;
		int Way;
	};
	constexpr FallTry FALLS[] = { { -150.f, 0.5f, 0.03125f, 1 }, { -200.f, 0.4f, 0.0259f, -1 }, { -260.f, 0.3f, 0.03125f, -1 }, { -120.f, 0.7f, 0.0259f, 1 }, { -60.f, 0.7f, 0.03125f, 1 },
		{ -280.f, 0.6f, 0.0265f, -1 }, { -100.f, 0.25f, 0.03125f, -1 }, { -230.f, 0.8f, 0.0253f, 1 }, { -330.f, 0.5f, 0.03125f, 1 }, { -60.f, 0.4f, 0.0262f, -1 } };

	// the rise's crossing tick: vz, where in it the line is met, the wall gap and the speed into the wall (bounce.cpp JOBS)
	struct RiseTry
	{
		float Vz, Part, Gap, Into;
		int Way;
	};
	constexpr RiseTry RISES[] = { { 200.f, 0.5f, 0.02734375f, 0.f, 1 }, { 200.f, 0.8f, 0.031f, 3.f, -1 }, { 120.f, 0.4f, 0.02734375f, 9.f, 1 }, { 120.f, 0.7f, 0.02734375f, 0.f, -1 },
		{ 260.f, 0.6f, 0.0625f, 6.f, 1 }, { 260.f, 0.3f, 0.02734375f, 16.f, -1 }, { 160.f, 0.9f, 0.031f, 3.f, 1 }, { 160.f, 0.2f, 0.051f, 20.f, -1 }, { 80.f, 0.6f, 0.02734375f, 0.f, 1 },
		{ 230.f, 0.4f, 0.031f, 25.f, -1 }, { 230.f, 0.7f, 0.02734375f, 0.f, 1 }, { 90.f, 0.8f, 0.0625f, 6.f, -1 } };

	struct RecipeRow
	{
		Finder::Kind Type;
		bool Head, Ducked;
	};
	constexpr RecipeRow RECIPES[] = { { Finder::Texturebug, false, false }, { Finder::Headsurf, true, false }, { Finder::Bounce, false, false }, { Finder::Bounce, true, false },
		{ Finder::Texturebug, false, true }, { Finder::Headsurf, true, true }, { Finder::Bounce, false, true }, { Finder::Bounce, true, true } };
	constexpr int RECIPE_COUNT = static_cast<int>(sizeof(RECIPES) / sizeof(RECIPES[0]));

	// what a live ride keeps between cmds in the engine: back as it was after a scan's step
	struct EngineKeep
	{
		NestedSearch Nested;
		SolveStats Stats = LastSolve;
		SolveLine Line = LastLine;
		int Runs = CandRuns, Probes = Queries;
		double Gap = RiseGap, Until = SearchUntilMs, Query = QueryMs;
		bool Steer = SteerHold;

		EngineKeep()
		{
			SearchUntilMs = 0.0;
			SteerHold = true;
		}
		~EngineKeep()
		{
			LastSolve = Stats;
			LastLine = Line;
			CandRuns = Runs;
			Queries = Probes;
			RiseGap = Gap;
			SearchUntilMs = Until;
			QueryMs = Query;
			SteerHold = Steer;
		}
		EngineKeep(const EngineKeep&) = delete;
		EngineKeep& operator=(const EngineKeep&) = delete;
	};
}

namespace Finder
{
	void Scan::Start(const Vector3D& eye, const Vector3D& point, const Vector3D& normal, float lowest, float highest, const bool kinds[KINDS], bool lengths)
	{
		*this = Scan{};
		Eye = eye;
		Point = point;
		Normal = normal;
		Along = Vector3D(-normal.y, normal.x, 0.f);
		Support = 16.f * (std::fabs(normal.x) + std::fabs(normal.y));
		// as head_lips.cpp ContactAlong
		Flat = std::fabs(normal.x) < 0.001f || std::fabs(normal.y) < 0.001f;
		Contact = Flat ? 0.f : (normal.x > 0.f ? -16.f : 16.f) * Along.x + (normal.y > 0.f ? -16.f : 16.f) * Along.y;
		Lowest = lowest;
		Highest = highest;
		MeshZ = lowest;
		std::copy(kinds, kinds + KINDS, Wanted);
		WantLengths = lengths;
		Stage = Rows;
	}

	float Scan::Progress() const
	{
		if (Stage == Tries)
			return static_cast<float>(EdgeAt) / static_cast<float>((std::max)(Edges.size(), size_t(1)));
		return Stage == Rows ? 0.f : 1.f;
	}

	// the column's line from the front into the wall at one height
	Scan::Row Scan::ReadRow(float z) const
	{
		Vector3D from = Point + Normal * ACROSS, to = Point - Normal * ACROSS;
		from.z = to.z = z;
		CGameTrace tr{};
		Row row;
		if (!TraceHull(W, from, to, Vector3D(0.f, 0.f, 0.f), Vector3D(0.f, 0.f, 0.f), tr) || TrickCore::StartSolid(tr) || !(tr.Fraction < 1.f))
			return row;
		row.Hit = true;
		row.Depth = ACROSS - 2.f * ACROSS * tr.Fraction;
		return row;
	}

	void Scan::AddEdge(float z, float depth, float slope, bool exact)
	{
		if (z < Lowest || z > Highest)
			return;
		for (const Edge& e : Edges)
			if (std::fabs(e.Z - z) < 0.03f && std::fabs(e.Depth - depth) < 0.1f)
				return;
		Edge e;
		e.Z = z;
		e.Depth = depth;
		e.Slope = slope;
		e.Exact = exact;
		Edges.push_back(e);
	}

	// the mesh's own edges: the only way to see a seam (the face goes on over it)
	void Scan::MeshEdges(float z)
	{
		const auto query = [&](float back, float front, float from, float to, std::vector<std::array<Vector3D, 3>>& tris)
			{
				const Vector3D a = Point - Normal * back, b = Point + Normal * front;
				const float half = 8.f; // along: QueryTris finds the meshes by boxes half its size
				bool nonMesh = false;
				return QueryTris(W, Vector3D((std::min)(a.x, b.x) - half, (std::min)(a.y, b.y) - half, from), Vector3D((std::max)(a.x, b.x) + half, (std::max)(a.y, b.y) + half, to), tris, nonMesh);
			};
		std::vector<std::array<Vector3D, 3>> tris;
		const float from = z - 1.f, to = (std::min)(z + CHUNK, Highest) + 1.f;
		// from the open side first: a clip in front of the wall is another mesh, a box that starts in the wall meets only one of them
		query(-1.f, ACROSS, from, to, tris);
		if (!query(ACROSS, ACROSS, from, to, tris))
			return;
		for (const auto& t : tris)
			for (int i = 0; i < 3; ++i)
			{
				const Vector3D a = t[i] - Point, b = t[(i + 1) % 3] - Point;
				const float ta = a.x * Along.x + a.y * Along.y, tb = b.x * Along.x + b.y * Along.y;
				if ((ta > 0.f) == (tb > 0.f))
					continue;
				const float k = ta / (ta - tb), slope = (b.z - a.z) / (tb - ta);
				const float depth = (a.x + (b.x - a.x) * k) * Normal.x + (a.y + (b.y - a.y) * k) * Normal.y;
				if (std::fabs(slope) > 0.35f || std::fabs(depth) > ACROSS)
					continue;
				const float at = t[i].z + (b.z - a.z) * k;
				// a slanted one inside a flat face is only how the face was cut up
				if (std::fabs(slope) > 0.01f)
				{
					const Row above = ReadRow(at + 0.3f), below = ReadRow(at - 0.3f);
					if (above.Hit == below.Hit && std::fabs(above.Depth - below.Depth) < 0.02f)
						continue;
				}
				AddEdge(at, depth, slope, true);
			}
	}

	// steps of the face up the column: props and other hulls have no mesh to read
	bool Scan::RowEdges(double until)
	{
		const int rows = static_cast<int>(std::ceil(Highest - Lowest)) + 1;
		for (; RowAt <= rows; ++RowAt)
		{
			if (AirModel::Clock() > until)
				return false;
			const float z = (std::min)(Lowest - 0.5f + static_cast<float>(RowAt), Highest + 0.5f);
			const Row row = ReadRow(z);
			// a face leaning back goes on by the same step every row
			const float step = row.Hit && LastRow.Hit ? row.Depth - LastRow.Depth : 0.f;
			if (RowAt > 0 && (row.Hit != LastRow.Hit || (std::fabs(step) > 0.7f && std::fabs(step - LastStep) > 0.35f)))
			{
				float a = z - 1.f, b = z;
				Row low = LastRow, high = row;
				for (int i = 0; i < 16; ++i)
				{
					const float mid = 0.5f * (a + b);
					const Row m = ReadRow(mid);
					const bool asLow = m.Hit == low.Hit && std::fabs(m.Depth - low.Depth) <= std::fabs(m.Depth - high.Depth);
					(asLow ? a : b) = mid;
					(asLow ? low : high) = m;
				}
				AddEdge(0.5f * (a + b), (std::max)(low.Hit ? low.Depth : -ACROSS, high.Hit ? high.Depth : -ACROSS), 0.f, false);
			}
			LastRow = row;
			LastStep = step;
		}
		return true;
	}

	Vector3D Scan::HullAt(const Edge& e, float along, const Recipe& r, float gap) const
	{
		Vector3D at = Point + Along * (along - Contact) + Normal * (e.Depth + Support + gap);
		at.z = LineAt(e, along, r.Head) - (r.Head ? r.Ducked ? DUCK : STAND : 0.f);
		return at;
	}

	// some of the hull there is in sight: the map is hollow, under its floors are edges too
	bool Scan::InSight(const Vector3D& from, const Edge& e, float along, const Recipe& r) const
	{
		const float top = r.Ducked ? DUCK : STAND;
		Vector3D at = HullAt(e, along, r, 0.5f);
		at.z += 4.f;
		for (int i = 0; i < 3; ++i, at.z += 0.5f * top - 4.f)
			if (TrickCore::SeenFrom(from, at, 1.f))
				return true;
		return false;
	}

	// the hull gets to the edge's plane there: nothing else holds it off
	bool Scan::Reachable(const Edge& e, float along, const Recipe& r, float* depth) const
	{
		const Vector3D mins(-16.f, -16.f, 0.f), maxs(16.f, 16.f, r.Ducked ? DUCK : STAND);
		for (int i = 0; i < 8; ++i)
		{
			const float out = i & 2 ? 0.25f : 4.f;
			Vector3D from = HullAt(e, along, r, out);
			from.z += (i & 1 ? 1.f : -1.f) * (i & 4 ? 0.4f : 2.f);
			const Vector3D to = from - Normal * (out + 0.25f);
			CGameTrace tr{};
			if (!TraceHull(W, from, to, mins, maxs, tr) || TrickCore::StartSolid(tr) || !(tr.Fraction < 1.f))
				continue;
			const float off = out - (out + 0.25f) * tr.Fraction - 0.03125f;
			if (tr.Normal.x * Normal.x + tr.Normal.y * Normal.y > 0.7f && std::fabs(off) < 0.06f + 2.f * std::fabs(tr.Normal.z))
			{
				// a line's end on a face is not exact to the 1/32 the hull keeps off it
				if (depth && std::fabs(tr.Normal.z) < 0.01f)
					*depth = e.Depth + off;
				return true;
			}
		}
		return false;
	}

	bool Scan::Place(const Edge& e, float along, float originZ, float gap, float into, int way, float vz, bool ducked, Body& out) const
	{
		out = Body{};
		AirModel::Player& p = out.P;
		p.Origin = Point + Along * (along - Contact) + Normal * (e.Depth + Support + gap);
		p.Origin.z = originZ;
		p.Velocity = NetVelocity(W, Along * (SPEED * static_cast<float>(way)) - Normal * into + Vector3D(0.f, 0.f, vz));
		p.Friction = vz > 0.f && vz <= 140.f ? 0.25f : 1.f;
		p.Ducked = ducked;
		out.Held = ducked ? IN_DUCK : 0;
		out.ViewYaw = std::atan2(-Normal.y, -Normal.x) * 57.29578f;
		out.Tick = 1000;

		CGameTrace tr{};
		return TraceHull(W, p.Origin, p.Origin, Vector3D(-16.f, -16.f, 0.f), Vector3D(16.f, 16.f, ducked ? DUCK : STAND), tr) && !TrickCore::StartSolid(tr);
	}

	int Scan::TryCount(const Recipe& r)
	{
		return r.Type == Headsurf ? 1 : static_cast<int>(r.Type == Bounce ? std::size(RISES) : std::size(FALLS));
	}

	bool Scan::Fall(const Edge& e, float along, const Recipe& r, int index)
	{
		const FallTry& f = FALLS[index];
		Body& b = Faller;
		if (!Running)
		{
			const float g = W.Rules.Gravity * TICK, first = (0.5f * g - f.Vz) * TICK, second = (1.5f * g - f.Vz) * TICK;
			if (!Place(e, along, LineAt(e, along, false) + first + second * f.Part, f.Gap, 0.f, f.Way, f.Vz, r.Ducked, b))
				return false;
			Ticks = Held = 0;
		}
		Running = false;

		Switches sw;
		sw.Leg = true;
		Result plan;
		plan.Duck = r.Ducked;
		SearchUntilMs = AirModel::Clock() + SIM_MS;
		SearchTick(nullptr, W, b, sw, plan);
		SearchUntilMs = 0.0;
		++Sims;
		const float line = LineAt(e, (b.P.Origin.x - Point.x) * Along.x + (b.P.Origin.y - Point.y) * Along.y + Contact, false);
		if (RidesOn(W, b, plan, HELD - 1, AirModel::Clock() + RIDE_MS) && std::fabs(plan.Pred.Origin.z - line) < 0.5f)
			return true;
		LegSurf::Plan press = plan.P;
		if (plan.Type == LegSurf::Kind::None)
		{
			press = LegSurf::Plan{};
			press.Yaw0 = press.Yaw1 = FLT_MIN;
		}
		Body end;
		const TickRec t = SimPlan(W, b, press, &end);
		if (!t.Ok || t.Ended || t.Origin.z < line - 0.5f)
			return false;
		Held = t.Vz > -9.5f && t.Vz <= RISE_VZ && std::fabs(t.Origin.z - line) < 0.5f ? Held + 1 : 0;
		if (Held >= HELD)
			return true;
		end.Held = b.Held;
		end.ViewYaw = b.ViewYaw;
		b = end;
		Running = ++Ticks < 3 + HELD;
		return false;
	}

	bool Scan::Rise(const Edge& e, float along, const Recipe& r, int index)
	{
		const RiseTry& f = RISES[index];
		const float up = (f.Vz - 0.5f * W.Rules.Gravity * TICK) * TICK, top = r.Head ? (r.Ducked ? DUCK : STAND) : 0.f, line = LineAt(e, along, r.Head);
		Body b;
		if (!Place(e, along, line - top - up * f.Part, f.Gap, f.Into, f.Way, f.Vz, r.Ducked, b))
			return false;

		Switches sw;
		(r.Head ? sw.HeadBounce : sw.Bounce) = true;
		Result plan;
		plan.Duck = r.Ducked;
		SearchUntilMs = AirModel::Clock() + SIM_MS;
		SearchTick(nullptr, W, b, sw, plan);
		SearchUntilMs = 0.0;
		++Sims;
		if (plan.Type != LegSurf::Kind::Bounce)
			return false;
		const TickRec t = SimPlan(W, b, plan.P);
		return t.Ok && !t.Ended && t.Vz <= RISE_VZ && std::fabs(t.Origin.z + top - line) < 1.f && std::hypot(t.Vx, t.Vy) > SPEED - 4.f;
	}

	bool Scan::Try(const Edge& e, float along, const Recipe& r, int index)
	{
		if (r.Type == Bounce)
			return Rise(e, along, r, index);
		if (r.Type == Texturebug)
			return Fall(e, along, r, index);

		HeadLips::Lip lip;
		lip.A = Point + Along * (along - 0.5f * HeadLips::PIECE) + Normal * e.Depth;
		lip.A.z = HeightAt(e, along);
		lip.Dir = Along;
		lip.B = lip.A + Along * HeadLips::PIECE;
		lip.Normal = Normal;
		lip.Length = HeadLips::PIECE;
		lip.Pieces = 1;
		return std::fabs(e.Slope) < 0.0025f && HeadLips::Holds(lip, 0, r.Ducked);
	}

	// the next offset of the dot's way to try: strides out, then the last one halved down to 4 u
	void Scan::NextLength()
	{
		if (Bad - Good > 4.f && Bad <= REACH)
			Probe = Bad - Good > STRIDE ? Good + STRIDE : 0.5f * (Good + Bad);
		else if (Bad > REACH && Good + STRIDE <= REACH)
			Probe = Good + STRIDE;
		else
		{
			Dot& dot = Dots[HitAt];
			(Way ? dot.From : dot.To) = Way ? -Good : Good;
			if (Way)
			{
				const Edge& e = Edges[Hits[HitAt].At];
				dot.A = dot.At + Along * dot.From;
				dot.B = dot.At + Along * dot.To;
				dot.A.z = HeightAt(e, dot.From);
				dot.B.z = HeightAt(e, dot.To);
				++HitAt;
			}
			Way = !Way;
			Good = 0.f;
			Bad = REACH + 1.f;
			Probe = STRIDE;
		}
		TryAt = -1;
	}

	bool Scan::Step(double ms)
	{
		if (Stage == Idle)
			return false;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		if (!services || !BuildWorld(pawn, services, W))
			return true;
		// the fake player's tick, not the live one's
		W.Times = GameTimes{};
		W.AccelMult = 1.f;

		const EngineKeep keep;
		const double from = AirModel::Clock(), until = from + ms;
		while (Stage != Idle && AirModel::Clock() < until)
		{
			if (Stage == Rows)
			{
				if (MeshZ < Highest)
				{
					MeshEdges(MeshZ);
					MeshZ += CHUNK;
					continue;
				}
				if (!RowEdges(until))
					break;
				std::sort(Edges.begin(), Edges.end(), [](const Edge& a, const Edge& b) { return a.Z > b.Z; });
				Stage = Tries;
			}
			else if (Stage == Tries)
			{
				if (EdgeAt >= Edges.size())
				{
					Stage = WantLengths && !Dots.empty() ? Lengths : Idle;
					Bad = REACH + 1.f;
					Probe = STRIDE;
					TryAt = -1;
					continue;
				}
				if (RecipeAt >= RECIPE_COUNT)
				{
					++EdgeAt;
					RecipeAt = 0;
					continue;
				}
				Edge& e = Edges[EdgeAt];
				const Recipe r{ RECIPES[RecipeAt].Type, RECIPES[RecipeAt].Head, RECIPES[RecipeAt].Ducked };
				const bool skip = !Running && (!Wanted[r.Type] || e.Done[r.Type] || (TryAt < 0 && (!Reachable(e, 0.f, r, e.Exact ? nullptr : &e.Depth) || !InSight(Eye, e, 0.f, r))));
				if (skip || (!Running && ++TryAt >= TryCount(r)))
				{
					++RecipeAt;
					TryAt = -1;
					continue;
				}
				if (!Try(e, 0.f, r, TryAt))
					continue;
				e.Done[r.Type] = true;
				Dot dot;
				dot.Type = r.Type;
				dot.At = dot.A = dot.B = Point + Normal * e.Depth;
				dot.At.z = dot.A.z = dot.B.z = e.Z;
				dot.Ducked = r.Ducked;
				dot.HeadLine = r.Head;
				Dots.push_back(dot);
				Hits.push_back({ EdgeAt, r, TryAt });
			}
			else
			{
				if (HitAt >= Hits.size())
				{
					Stage = Idle;
					continue;
				}
				const Hit& hit = Hits[HitAt];
				const Edge& e = Edges[hit.At];
				const float along = Way ? -Probe : Probe;
				// the way in that held at the dot first
				TryAt += !Running;
				const int index = TryAt == 0 ? hit.Index : TryAt <= hit.Index ? TryAt - 1 : TryAt;
				const bool out = !Running && (TryAt >= TryCount(hit.R) || (TryAt == 0 && (!Reachable(e, along, hit.R) ||
					!InSight(HullAt(e, Way ? -Good : Good, hit.R, 0.5f) + Vector3D(0.f, 0.f, 0.5f * (hit.R.Ducked ? DUCK : STAND)), e, along, hit.R))));
				if (out)
					Bad = Probe;
				else if (Try(e, along, hit.R, index))
					Good = Probe;
				else
					continue;
				NextLength();
			}
		}
		SpentMs += AirModel::Clock() - from;
		return Stage != Idle;
	}
}
