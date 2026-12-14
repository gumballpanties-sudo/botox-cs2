#include "corner_stuck_search.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace LegSurf;

namespace
{
	constexpr float VERTICAL_NZ = 0.01f;   // a wall triangle's normal z at most
	constexpr float SAME_XY = 0.01f;       // an edge is vertical when its ends are this close flat
	constexpr float MIN_EDGE = 1.f;
	constexpr float MIN_OVERLAP = 4.f;     // corner edge and hull share this much height
	constexpr float FACES_APART = 0.95f;   // normal dot: two faces, not one face cut in two (nor a sheet's two sides at -0.95)

	LegSurf::Plan Press(float yaw, bool duck, int cut)
	{
		LegSurf::Plan p;
		p.Type = cut ? 2 : 1;
		p.N = cut;
		p.Fwd0 = true;
		p.Fwd1 = false;
		p.Yaw0 = p.Yaw1 = Norm180(yaw);
		p.Duck = duck;
		return p;
	}

	float EdgeDist(const Vector3D& o, const CornerStuck::Corner& c)
	{
		return std::hypot(o.x + c.Vx - c.P.x, o.y + c.Vy - c.P.y);
	}

	// v turned by the quaternion q (x y z w)
	Vector3D Rotate(const float q[4], const Vector3D& v)
	{
		const Vector3D u(q[0], q[1], q[2]);
		const Vector3D t = PhysicsMesh::Cross(u, v);
		const Vector3D t2(2.f * t.x, 2.f * t.y, 2.f * t.z);
		const Vector3D c = PhysicsMesh::Cross(u, t2);
		return Vector3D(v.x + q[3] * t2.x + c.x, v.y + q[3] * t2.y + c.y, v.z + q[3] * t2.z + c.z);
	}

	bool Late(double untilMs)
	{
		return untilMs > 0.0 && AirModel::Clock() >= untilMs;
	}

	// longest run of true, its first index and length (0 = none)
	int LongestRun(const bool* ok, int n, int& at)
	{
		int len = 0;
		at = -1;
		for (int i = 0; i < n;)
		{
			if (!ok[i])
			{
				++i;
				continue;
			}
			int j = i;
			while (j < n && ok[j])
				++j;
			if (j - i > len)
			{
				len = j - i;
				at = i;
			}
			i = j;
		}
		return len;
	}
}

namespace CornerStuck
{
	bool Held(const Body& b, const TickRec& r)
	{
		return r.Ok && !r.Ended && r.Origin.z == b.P.Origin.z && std::hypot(r.Origin.x - b.P.Origin.x, r.Origin.y - b.P.Origin.y) < 0.01f;
	}

	bool FindCorners(const World& w, const Body& b, float reach, std::vector<Corner>& out, int& tris)
	{
		out.clear();
		const Vector3D& o = b.P.Origin;
		const float half = w.HullHalf, h = b.P.Ducked ? 54.f : w.Rules.Maxs.z;
		std::vector<std::array<Vector3D, 3>> list;
		bool nonMesh = false;
		if (!QueryTris(w, Vector3D(o.x - half - reach, o.y - half - reach, o.z - 64.f), Vector3D(o.x + half + reach, o.y + half + reach, o.z + h + 8.f), list, nonMesh))
			return false;
		// QueryTris finds its meshes by probes from the box's middle: a corner's own mesh can stay unseen (lab de_nuke -748 -1294 at z 35).
		// The hull swept flat out to the reach finds the walls around it. Posed meshes too (static props: live 12-14 de_nuke pillar
		// 1408 -800 never seen, the steer chased a corner of the world mesh 8 u inside it): their triangles come in the prop's space
		{
			uintptr_t seen[8] = {};
			int nSeen = 0;
			const Vector3D mins(-half, -half, 0.f), maxs(half, half, h);
			const Vector3D lo(o.x - half - reach, o.y - half - reach, o.z - 64.f), hi(o.x + half + reach, o.y + half + reach, o.z + h + 8.f);
			for (int i = 0; i < 8; ++i)
			{
				const float a = 0.7853982f * i;
				const Vector3D to(o.x + std::cos(a) * reach, o.y + std::sin(a) * reach, o.z);
				CGameTrace tr{};
				if (!TraceHull(w, o, to, mins, maxs, tr) || !(tr.Fraction < 1.f) || TrickCore::StartSolid(tr))
					continue;
				const uintptr_t mesh = PhysicsMesh::ShapeMesh(tr);
				const uintptr_t shape = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(&tr) + 0x20);  // one per placed instance
				bool dup = !mesh;
				for (int k = 0; k < nSeen && !dup; ++k)
					dup = seen[k] == shape;
				if (dup)
					continue;
				seen[nSeen++] = shape;
				float pos[3], rot[4];
				PhysicsMesh::PoseOf(tr, pos, rot);
				const bool posed = std::fabs(pos[0]) > 0.001f || std::fabs(pos[1]) > 0.001f || std::fabs(pos[2]) > 0.001f ||
					std::fabs(rot[0]) > 0.0001f || std::fabs(rot[1]) > 0.0001f || std::fabs(rot[2]) > 0.0001f;
				const Vector3D at(pos[0], pos[1], pos[2]);
				const float inv[4] = { -rot[0], -rot[1], -rot[2], rot[3] };
				Vector3D llo = lo, lhi = hi;
				if (posed)
				{
					llo = Vector3D(FLT_MAX, FLT_MAX, FLT_MAX);
					lhi = Vector3D(-FLT_MAX, -FLT_MAX, -FLT_MAX);
					for (int k = 0; k < 8; ++k)
					{
						const Vector3D l = Rotate(inv, PhysicsMesh::Sub(Vector3D(k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z), at));
						llo = Vector3D((std::min)(llo.x, l.x), (std::min)(llo.y, l.y), (std::min)(llo.z, l.z));
						lhi = Vector3D((std::max)(lhi.x, l.x), (std::max)(lhi.y, l.y), (std::max)(lhi.z, l.z));
					}
				}
				// a posed mesh counts only if one of its faces turned by the pose matches the hit's normal (wrong pose rule = left out)
				std::vector<std::array<Vector3D, 3>> got;
				bool faceMatch = !posed;
				PhysicsMesh::ForTriangles(mesh, llo, lhi, [&](int, const Vector3D l[3]) -> bool
					{
						Vector3D c[3] = { l[0], l[1], l[2] };
						if (posed)
							for (Vector3D& v : c)
								v = PhysicsMesh::Add(Rotate(rot, v), at, 1.f);
						const float minZ = (std::min)({ c[0].z, c[1].z, c[2].z }), maxZ = (std::max)({ c[0].z, c[1].z, c[2].z });
						if (minZ > hi.z || maxZ < lo.z)
							return true;
						got.push_back({ c[0], c[1], c[2] });
						if (!faceMatch)
						{
							const Vector3D n = PhysicsMesh::Cross(PhysicsMesh::Sub(c[1], c[0]), PhysicsMesh::Sub(c[2], c[0]));
							const float len = PhysicsMesh::Length(n);
							faceMatch = len > 0.001f && std::fabs(n.x * tr.Normal.x + n.y * tr.Normal.y + n.z * tr.Normal.z) > 0.999f * len;
						}
						return true;
					});
				if (posed)
					++(faceMatch ? PosedRead : PosedRejected);
				if (faceMatch)
					list.insert(list.end(), got.begin(), got.end());
			}
		}
		tris = static_cast<int>(list.size());

		struct Seg
		{
			float Z0, Z1, Nx, Ny;
			Vector3D Mid, At;
		};
		std::map<std::pair<long, long>, std::vector<Seg>> cols;
		for (const auto& t : list)
		{
			Vector3D n = PhysicsMesh::Cross(PhysicsMesh::Sub(t[1], t[0]), PhysicsMesh::Sub(t[2], t[0]));
			const float len = PhysicsMesh::Length(n);
			if (!(len > 0.001f) || std::fabs(n.z / len) > VERTICAL_NZ)
				continue;
			const float flat = std::hypot(n.x, n.y);
			const Vector3D mid((t[0].x + t[1].x + t[2].x) / 3.f, (t[0].y + t[1].y + t[2].y) / 3.f, (t[0].z + t[1].z + t[2].z) / 3.f);
			for (int i = 0; i < 3; ++i)
			{
				const Vector3D& a = t[i];
				const Vector3D& e = t[(i + 1) % 3];
				if (std::fabs(a.x - e.x) > SAME_XY || std::fabs(a.y - e.y) > SAME_XY || std::fabs(a.z - e.z) < MIN_EDGE)
					continue;
				cols[{ std::lround(a.x * 16.f), std::lround(a.y * 16.f) }].push_back({ (std::min)(a.z, e.z), (std::max)(a.z, e.z), n.x / flat, n.y / flat, mid, a });
			}
		}

		for (const auto& [key, segs] : cols)
		{
			int ia = -1, ib = -1;
			float lowest = FACES_APART;
			for (size_t i = 0; i < segs.size(); ++i)
				for (size_t j = i + 1; j < segs.size(); ++j)
				{
					const float d = segs[i].Nx * segs[j].Nx + segs[i].Ny * segs[j].Ny;
					if (d < lowest && d > -FACES_APART)
					{
						lowest = d;
						ia = static_cast<int>(i);
						ib = static_cast<int>(j);
					}
				}
			if (ia < 0)
				continue;

			const Seg& A = segs[ia];
			const Seg& B = segs[ib];
			const Vector3D p = A.At;
			// outer corner: each face's middle lies behind the other face's plane
			if (!((A.Mid.x - p.x) * B.Nx + (A.Mid.y - p.y) * B.Ny < 0.f && (B.Mid.x - p.x) * A.Nx + (B.Mid.y - p.y) * A.Ny < 0.f))
				continue;

			float zlo = FLT_MAX, zhi = -FLT_MAX;
			for (const Seg& s : segs)
			{
				zlo = (std::min)(zlo, s.Z0);
				zhi = (std::max)(zhi, s.Z1);
			}
			const float overlap = (std::min)(zhi, o.z + h) - (std::max)(zlo, o.z);
			if (overlap < MIN_OVERLAP)
				continue;

			const float bl = std::hypot(A.Nx + B.Nx, A.Ny + B.Ny);
			if (!(bl > 0.01f))
				continue;
			Corner c;
			c.P = Vector3D(p.x, p.y, zlo);
			c.NAx = A.Nx; c.NAy = A.Ny;
			c.NBx = B.Nx; c.NBy = B.Ny;
			c.ZLo = zlo; c.ZHi = zhi;
			c.Bx = (A.Nx + B.Nx) / bl;
			c.By = (A.Ny + B.Ny) / bl;
			c.Vx = c.Bx > 0.f ? -half : half;
			c.Vy = c.By > 0.f ? -half : half;
			c.Dist = EdgeDist(o, c);
			if (c.Dist > reach)
				continue;

			// open outside (the winding gave the normals): a small box just out of the corner, at the shared height, must not start solid
			const float zm = 0.5f * ((std::max)(zlo, o.z) + (std::min)(zhi, o.z + h));
			const Vector3D q(p.x + c.Bx, p.y + c.By, zm);
			CGameTrace tr{};
			if (!TraceHull(w, q, q, Vector3D(-0.25f, -0.25f, -0.25f), Vector3D(0.25f, 0.25f, 0.25f), tr) || TrickCore::StartSolid(tr))
				continue;
			// the pocket itself open: the hull with its edge on the corner, 0.05 u out, over the height it shares with the corner; shut =
			// sorted last. Live de_nuke 1024 -1536: another mesh sticks out past it (1024.25 -1537), the hull never gets there, steer
			// chased it all session. Not dropped: a real corner shut at this height opens lower (lab: dropping lost 4 catches)
			{
				const float z0 = (std::max)(zlo, o.z), z1 = (std::min)(zhi, o.z + h);
				const Vector3D at(p.x - c.Vx + c.Bx * 0.05f, p.y - c.Vy + c.By * 0.05f, z0);
				CGameTrace pt{};
				c.Blocked = !TraceHull(w, at, at, Vector3D(-half, -half, 0.f), Vector3D(half, half, z1 - z0), pt) || TrickCore::StartSolid(pt);
			}
			out.push_back(c);
		}
		std::sort(out.begin(), out.end(), [](const Corner& a, const Corner& c) { return a.Blocked != c.Blocked ? c.Blocked : a.Dist < c.Dist; });
		return !out.empty();
	}

	bool Search(const World& w, const Body& b, const Corner& c, const Hint& hint, float snapRange, double untilMs, Found& out, float riseRange)
	{
		out = Found{};
		const float toward = std::atan2(-c.By, -c.Bx) * 57.29577951f;
		const bool duck = b.P.Ducked;

		// one press that holds: the cmd's plan. Depth = ticks the same press keeps the hull held from here, up to HOLD_DEPTH; the deepest
		// wins, a full one ends the search (user 12-14 "hold longer once stuck": live chains of 1..10 cmd hangs, the pick held a tick
		// or two, then the hull slipped / drifted out of its cell)
		int bestDepth = 0;
		const auto consider = [&](float yaw, int cut) -> bool
			{
				const LegSurf::Plan p = Press(yaw, duck, cut);
				Body cur = b, next;
				TickRec first;
				int n = 0;
				for (; n < HOLD_DEPTH; ++n)
				{
					const TickRec r = SimPlan(w, cur, p, &next);
					++out.Sims;
					if (!Held(cur, r))
						break;
					if (n == 0)
						first = r;
					cur = next;
				}
				if (n > bestDepth)
				{
					bestDepth = n;
					out.Type = Kind::Hold;
					out.P = p;
					out.Pred = first;
					out.Window = 1;
					out.WindowLo = out.WindowHi = p.Yaw0;
				}
				return n >= HOLD_DEPTH;
			};

		// one press kept `ticks` ticks from b: end + its first tick. False: landed / not simulated
		const auto run = [&](float yaw, int cut, int ticks, Body& at, TickRec& first) -> bool
			{
				const LegSurf::Plan p = Press(yaw, duck, cut);
				Body cur = b, next;
				for (int t = 0; t < ticks; ++t)
				{
					const TickRec r = SimPlan(w, cur, p, &next);
					++out.Sims;
					if (!r.Ok || r.Ended)
						return false;
					if (t == 0)
						first = r;
					cur = next;
				}
				at = cur;
				return true;
			};
		// held last cmd: the same press (HOLD_DEPTH sims while the hull hangs), else the window moved a little with the speed the held
		// tick left: out from the last yaw half a degree at a time, both press kinds (lab: flickers 381 -> 221, catches 16.5 -> 25.9 %)
		if (hint.Valid && hint.Held && c.Dist < HOLD_NEAR)
		{
			const int lastN = hint.P.Type == 2 ? hint.P.N : 0;
			if (consider(hint.P.Yaw0, lastN))
				return true;
			for (int i = 1; i <= 12 && !out.OutOfTime; ++i)
				for (int sgn = -1; sgn <= 1 && !out.OutOfTime; sgn += 2)
					for (int ci = 0; ci <= (lastN > 1 ? 2 : 1); ++ci)
					{
						if (Late(untilMs))
						{
							out.OutOfTime = true;
							break;
						}
						if (consider(hint.P.Yaw0 + sgn * 0.5f * i, ci < 2 ? ci : lastN))
							return true;
					}
			if (bestDepth > 0 && out.OutOfTime)
				return true;
		}

		// every yaw, whole-tick press then 1/64 press: held ones by kind; each press's end, for the commit look
		bool ok[2][YAWS] = {};
		Body ends[2][YAWS];
		bool alive[2][YAWS] = {};
		float minD = FLT_MAX, snapD = FLT_MAX, snapZ = -FLT_MAX, snapEnd = 0.f;
		float snapYaw = 0.f;
		int snapCut = 0;
		for (int cut = 0; cut <= 1 && !out.OutOfTime; ++cut)
			for (int k = 0; k < YAWS; ++k)
			{
				if (Late(untilMs))
				{
					out.OutOfTime = true;
					break;
				}
				const LegSurf::Plan p = Press(toward - 90.f + YAW_STEP * k, duck, cut);
				const TickRec r = SimPlan(w, b, p, &ends[cut][k]);
				++out.Sims;
				if (!r.Ok || r.Ended)
					continue;
				alive[cut][k] = true;
				ok[cut][k] = Held(b, r);
				const float end = EdgeDist(r.Origin, c);
				minD = (std::min)(minD, end);
				// near the corner the steer's score adds where a coast tick after puts the hull: speed left over drifts it out of the
				// contact band, every tick out of the band is a hold chance lost (lab 12-14 eve: along 49.9 -> 56.1 %, jumps +1..4 pt)
				float d = end;
				if (c.Dist < GLUE_NEAR)
				{
					LegSurf::Plan coast = Press(0.f, duck, 0);
					coast.Fwd0 = false;
					const TickRec r2 = SimPlan(w, ends[cut][k], coast);
					++out.Sims;
					d += (r2.Ok && !r2.Ended) ? EdgeDist(r2.Origin, c) : 1.f;
				}
				if (d < snapD - 1e-4f || (std::fabs(d - snapD) <= 1e-4f && r.Origin.z > snapZ))
				{
					snapD = d;
					snapEnd = end;
					snapZ = r.Origin.z;
					snapYaw = toward - 90.f + YAW_STEP * k;
					snapCut = cut;
				}
			}

		// hold: the fan's holding yaws (whole-tick press first), each run from its middle out (margin both ways for the game's own
		// bits; an even run's middle falls between two yaws that hold); the deepest
		int winLen = 0;
		float winLo = 0.f, winHi = 0.f;
		for (int cut = 0; cut <= 1 && c.Dist < HOLD_NEAR; ++cut)
			for (int at = 0; at < YAWS;)
			{
				if (!ok[cut][at])
				{
					++at;
					continue;
				}
				int len = 0;
				while (at + len < YAWS && ok[cut][at + len])
					++len;
				const float lo = toward - 90.f + YAW_STEP * at, hi = lo + YAW_STEP * (len - 1);
				if (len > winLen)
				{
					winLen = len;
					winLo = Norm180(lo);
					winHi = Norm180(hi);
				}
				bool full = (len & 1) == 0 && consider(0.5f * (lo + hi), cut);
				for (int i = 0; i < len && !full; ++i)
				{
					const int k = at + len / 2 + ((i & 1) ? (i + 1) / 2 : -(i / 2));
					full = k >= at && k < at + len && consider(toward - 90.f + YAW_STEP * k, cut);
				}
				if (full)
				{
					out.Window = len;
					out.WindowLo = Norm180(lo);
					out.WindowHi = Norm180(hi);
					return true;
				}
				at += len;
			}
		if (bestDepth > 0)
		{
			if (winLen > 0)
			{
				out.Window = winLen;
				out.WindowLo = winLo;
				out.WindowHi = winHi;
			}
			return true;
		}

		// on the corner already (a press ends on its edge) but no fan yaw holds: windows narrower than 3 deg, 1 deg steps
		if (minD < 0.1f && c.Dist < HOLD_NEAR)
			for (int cut = 0; cut <= 1 && !out.OutOfTime; ++cut)
				for (int k = 1; k < (YAWS - 1) * 3; ++k)
				{
					if (k % 3 == 0)
						continue;
					if (Late(untilMs))
					{
						out.OutOfTime = true;
						break;
					}
					if (consider(toward - 90.f + k, cut))
						return true;
				}
		if (bestDepth > 0)
			return true;

		// commit (no steering otherwise): one press kept 1..COMMIT_TICKS ticks whose end is in the pocket with a hold after it. The
		// press goes out this cmd only; the next cmd finds the same rest of it (or the hold). Ends nearest the corner get the hold fan
		struct End
		{
			float D;
			int Cut, K, Ticks;
		};
		std::vector<End> cands;
		// moving away from the corner (flat) and out of the magnet: no commit can end on it, skip the rollouts (live: 1000-4000 sims a cmd)
		const float tx = c.P.x - (b.P.Origin.x + c.Vx), ty = c.P.y - (b.P.Origin.y + c.Vy);
		// nor when the corner is further than COMMIT_TICKS can carry the hull (flat speed + 30 u/s of air accel a tick)
		const float carry = (std::hypot(b.P.Velocity.x, b.P.Velocity.y) + 30.f * COMMIT_TICKS) * COMMIT_TICKS / 64.f + COMMIT_NEAR;
		// rising: the steer's reach is the wider riseRange, the pocket wanted before the apex (lab jump 16 u at range 10: 26.4 -> 33.9 %)
		const float range = b.P.Velocity.z > 0.f ? (std::max)(snapRange, riseRange) : snapRange;
		const bool closing = (tx * b.P.Velocity.x + ty * b.P.Velocity.y > 0.f && c.Dist < carry) || c.Dist < range;
		for (int t = 1; closing && t <= COMMIT_TICKS && !out.OutOfTime; ++t)
			for (int cut = 0; cut <= 1 && !out.OutOfTime; ++cut)
				for (int k = 0; k < YAWS; ++k)
				{
					if (!alive[cut][k])
						continue;
					if (t > 1)
					{
						if (Late(untilMs))
						{
							out.OutOfTime = true;
							break;
						}
						Body next;
						const TickRec r = SimPlan(w, ends[cut][k], Press(toward - 90.f + YAW_STEP * k, duck, cut), &next);
						++out.Sims;
						if (!r.Ok || r.Ended)
						{
							alive[cut][k] = false;
							continue;
						}
						ends[cut][k] = next;
					}
					const float d = EdgeDist(ends[cut][k].P.Origin, c);
					if (d < COMMIT_NEAR)
						cands.push_back({ d, cut, k, t });
				}
		// the rollouts overwrite ends[]: the look re-runs a candidate's press from the start (t sims) before its hold fan
		std::sort(cands.begin(), cands.end(), [](const End& x, const End& y) { return x.D < y.D || (x.D == y.D && x.Ticks < y.Ticks); });
		int bestHolds = 0;
		for (size_t i = 0; i < cands.size() && i < LOOK_K && !out.OutOfTime; ++i)
		{
			const End& e = cands[i];
			if (Late(untilMs))
			{
				out.OutOfTime = true;
				break;
			}
			const float yaw = toward - 90.f + YAW_STEP * e.K, d = e.D;
			const LegSurf::Plan p = Press(yaw, duck, e.Cut);
			Body at;
			TickRec first;
			if (!run(yaw, e.Cut, e.Ticks, at, first))
				continue;
			int holds = 0;
			for (int cut = 0; cut <= 1 && !out.OutOfTime; ++cut)
				for (int k = 0; k < YAWS; k += LOOK_STRIDE)
				{
					if (Late(untilMs))
					{
						out.OutOfTime = true;
						break;
					}
					++out.Sims;
					holds += Held(at, SimPlan(w, at, Press(toward - 90.f + YAW_STEP * k, duck, cut)));
				}
			if (holds > bestHolds)
			{
				bestHolds = holds;
				out.Type = Kind::Commit;
				out.P = p;
				out.Pred = first;
				out.Dist = d;
				out.Ahead = e.Ticks;
			}
		}
		out.Look = bestHolds;
		if (bestHolds > 0)
			return true;

		// still on the corner: other press lengths (N/64 of the tick pressed = other push strengths), every fan yaw; each length's
		// longest run of holding yaws, its middle, the deepest. Last, time left only: before the commit it ate the live allowance
		// (lab 12-14 eve, 6 ms: falling 28.1 -> 32.9 %, along 40.5 -> 52.0 % moved here; it rarely holds)
		if (minD < 0.1f && c.Dist < HOLD_NEAR && !out.OutOfTime)
		{
			for (const int n : LENGTHS)
			{
				bool okN[YAWS] = {};
				for (int k = 0; k < YAWS; ++k)
				{
					if (Late(untilMs))
					{
						out.OutOfTime = true;
						break;
					}
					okN[k] = Held(b, SimPlan(w, b, Press(toward - 90.f + YAW_STEP * k, duck, n)));
					++out.Sims;
				}
				int at = 0;
				const int len = LongestRun(okN, YAWS, at);
				if (len > 0 && consider(toward - 90.f + YAW_STEP * (at + len / 2), n))
				{
					out.Window = len;
					return true;
				}
				if (out.OutOfTime)
					break;
			}
			if (bestDepth > 0)
				return true;
		}

		// magnet: the hull's edge within snapRange of the corner's (SNAP: the user brought it there; steer option: wider, rising wider
		// still) -> the press that ends nearest it (the pocket is ~0.05 u: only small steps reach it). Further out the cmd stays the user's
		// not to a Blocked corner (the hull does not fit its pocket at this height: live 12-14 1400 -792, a corner inside a prop, steered
		// into the prop's face 8 u off it for 5 jumps; lab: no catch lost)
		if (!c.Blocked && c.Dist < range && snapD < FLT_MAX)
		{
			Body at;
			TickRec first;
			if (!run(snapYaw, snapCut, 1, at, first))
				return false;
			out.Type = Kind::Snap;
			out.P = Press(snapYaw, duck, snapCut);
			out.Pred = first;
			out.Dist = snapEnd;
			return true;
		}
		return false;
	}
}
