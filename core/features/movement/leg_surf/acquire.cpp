#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace LegSurf
{
	namespace
	{
		struct Probe
		{
			bool Hit = false;
			float Nx = 0.f, Ny = 0.f, Gap = 0.f;
			bool Mesh = false, Ground = false;
			float GroundZ = 0.f, MinGap = 0.f;
		};

		struct Tr
		{
			bool Solid = true;
			float Frac = 1.f;
			Vector3D N;
			bool Mesh = false;
		};

		float Hyp(float x, float y)
		{
			return static_cast<float>(std::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y));
		}

		float Clamp01(float x)
		{
			return x > 1.f ? 1.f : (std::max)(0.f, x);
		}

		bool ClipEdge(float ta, float tb, float za, float zb, float lo, float hi, float& z0, float& z1)
		{
			const float dt = tb - ta;
			const float s0 = Clamp01((lo - ta) / dt), s1 = Clamp01((hi - ta) / dt);
			if (s0 == s1)
				return false;
			z0 = za + (zb - za) * s0;
			z1 = za + (zb - za) * s1;
			return true;
		}

		// a failed trace reads as start solid: every caller skips those
		Tr Trace(const World& w, const Vector3D& from, const Vector3D& to, float z0, float z1)
		{
			Tr out;
			CGameTrace tr{};
			if (!TraceHull(w, from, to, Vector3D(-16.f, -16.f, z0), Vector3D(16.f, 16.f, z1), tr))
				return out;
			out.Solid = TrickCore::StartSolid(tr);
			out.Frac = tr.Fraction;
			out.N = tr.Normal;
			// unsure: no tri id in the host trace; mesh = the hit shape is an unscaled triangle mesh
			out.Mesh = (out.Solid || out.Frac < 1.f) && PhysicsMesh::ShapeMesh(tr) != 0;
			return out;
		}

		// nothing in the box everything within 2 u of the hull is in (its upper half swept): one trace for the 8 rays, the same answer
		bool Open(const World& w, const Vector3D& o, float z0, float z1)
		{
			constexpr float R = 18.125f, PAD = 0.125f;
			const float half = (z1 - z0) * 0.5f;
			CGameTrace tr{};
			return TraceHull(w, o, Vector3D(o.x, o.y, o.z + half), Vector3D(-R, -R, z0 - PAD), Vector3D(R, R, z0 + half + PAD), tr)
				&& !TrickCore::StartSolid(tr) && !(tr.Fraction < 1.f);
		}

		Probe HullProbe8(const World& w, const Vector3D& o, float z0, float z1)
		{
			if (Open(w, o, z0, z1))
				return Probe{};
			static constexpr float D = 0.70710677f;
			static constexpr float dirs[8][2] = { { 1.f, 0.f }, { -1.f, 0.f }, { 0.f, 1.f }, { 0.f, -1.f }, { D, D }, { D, -D }, { -D, D }, { -D, -D } };

			Probe out;
			bool found = false, solid = false;
			float best = 0.f;
			for (const auto& d : dirs)
			{
				const Tr t = Trace(w, o, Vector3D(o.x + 2.f * d[0], o.y + 2.f * d[1], o.z), z0, z1);
				const float l = Hyp(t.N.x, t.N.y);
				if (!((t.Solid || t.Frac < 1.f) && l >= 0.5f && std::fabs(t.N.z) <= 0.2f))
					continue;
				const float g = t.Solid ? 0.f : -(2.f * t.Frac) * ((t.N.x / l) * d[0] + (t.N.y / l) * d[1]) + 1.f / 32.f;
				if (g > 2.f)
					continue;
				if (!found || g < best)
				{
					best = g;
					out.Nx = t.N.x / l;
					out.Ny = t.N.y / l;
					out.Mesh = t.Mesh;
					solid = t.Solid;
				}
				found = true;
			}

			out.Hit = found;
			out.Gap = best;
			out.MinGap = best;
			if (found)
			{
				const Tr t = Trace(w, Vector3D(o.x + 0.25f * out.Nx, o.y + 0.25f * out.Ny, o.z), Vector3D(o.x - 2.f * out.Nx, o.y - 2.f * out.Ny, o.z), z0, z1);
				if (t.Solid || t.Frac <= 0.f || t.Frac >= 1.f || std::fabs(t.N.z) > 0.2f)
				{
					if (solid)
						out.Hit = false;
				}
				else
				{
					out.Gap = t.Frac * 2.25f - 0.25f + 1.f / 32.f;
					out.MinGap = (std::min)(out.Gap, best);
				}
			}
			return out;
		}

		void GroundCheck(const World& w, const Vector3D& o, float h, float margin, Probe& p)
		{
			const float k = p.Gap + 0.5f;
			const Vector3D at(o.x - k * p.Nx, o.y - k * p.Ny, o.z);
			const Tr g = Trace(w, at, Vector3D(at.x, at.y, o.z - margin), 0.f, h);
			if (!g.Solid && g.Frac < 1.f && g.N.z >= 0.7f)
			{
				p.Ground = true;
				p.GroundZ = o.z - g.Frac * margin - 1.f / 32.f;
			}
		}

		Line MakeLine(float zMin, float zMax, float ta, float za, float tb, float zb)
		{
			Line e;
			e.ZMin = zMin;
			e.ZMax = zMax;
			if (ta < tb)
			{
				e.TLo = ta; e.ZLo = za; e.THi = tb; e.ZHi = zb;
			}
			else
			{
				e.TLo = tb; e.ZLo = zb; e.THi = ta; e.ZHi = za;
			}
			return e;
		}

		void AddUnique(Line* list, int& count, const Line& e)
		{
			for (int i = 0; i < count; ++i)
				if (list[i].ZMin == e.ZMin && list[i].ZMax == e.ZMax)
					return;
			if (count < 8)
				list[count++] = e;
		}

		// descending by zMax then zMin; same (zMin, zMax) merges, level pieces of one height join along the wall
		void InsertSorted(Line* list, int& count, const Line& e, bool horiz)
		{
			for (int i = 0; i < count; ++i)
			{
				Line& o = list[i];
				if (o.ZMin == e.ZMin && o.ZMax == e.ZMax)
				{
					o.FaceBelow = (std::max)(o.FaceBelow, e.FaceBelow);
					if (horiz && o.ZLo == e.ZLo && o.ZLo == o.ZHi)
					{
						o.TLo = (std::min)(o.TLo, e.TLo);
						o.THi = (std::max)(o.THi, e.THi);
					}
					return;
				}
				if (o.ZMax < e.ZMax || (o.ZMax == e.ZMax && o.ZMin < e.ZMin))
				{
					const int n = (std::min)(count, 7);
					for (int j = n; j > i; --j)
						list[j] = list[j - 1];
					list[i] = e;
					count = n + 1;
					return;
				}
			}
			if (count < 8)
				list[count++] = e;
		}
	}

	bool Acquire(const World& w, Sit& s)
	{
		if (!s.S)
			return false;

		{
			Sit fresh;
			fresh.S = s.S;
			fresh.Base = s.Base;
			fresh.Tick = s.Tick;
			fresh.LegFlag = s.LegFlag;
			fresh.HeadFlag = s.HeadFlag;
			s = fresh;
		}

		const AirModel::Player& S = s.S->P;
		// a duck twin (Base = the body before the duck) is the game's tick after its duck step: the move starts from it
		const Body& start = *s.S;
		const float h = S.Ducked ? 54.f : 72.f;
		const float feet = S.Origin.z, head = feet + h;
		const float G1 = w.Rules.AirAccelerate, G2 = w.Rules.AirWishSpeed, maxSpeed = S.Ducked ? w.Rules.MaxSpeed * DUCK_WISH : w.Rules.MaxSpeed;

		// open air: no coast tick, no mesh read. Falls only, the bounce search reads Rising of a miss too
		if (S.Velocity.z <= RISE_VZ && Open(w, S.Origin, -(6.f * (std::fabs(S.Velocity.z) + w.Rules.Gravity / 64.f) / 64.f + 3.25f), h + 0.25f))
			return false;

		// 2.1 one coast tick
		Plan coast;
		coast.Type = 1;
		coast.Duck = (s.S->Held & IN_DUCK) != 0 || S.Ducked;
		Body end = start;
		const TickRec r = SimPlan(w, start, coast, &end);
		if (!TrickCore::Finite(r.Origin))
			return false;

		s.Pred = r.Origin;
		s.Dz = feet - r.Origin.z;
		s.Rising = s.Dz < 0.f && S.Velocity.z > RISE_VZ;
		const bool rising = s.Rising;
		// AccelMult = the live tick's friction; a later tick of a rise has its own (a quarter once vz is 140 or less)
		const float f140 = rising ? start.P.Friction : w.AccelMult;
		const float drop = rising ? -s.Dz : (std::max)(s.Dz, 0.f);
		// unsure: Vz0 = the clone's end vz as SimPlan reports it (game's end-of-tick vz transform not decoded)
		s.Vz0 = r.Vz;
		const float dH = Hyp(r.Origin.x - S.Origin.x, r.Origin.y - S.Origin.y);

		// 2.2 plane search
		const float margin = 6.f * drop + 3.f;
		bool nonMesh = false;
		std::vector<std::array<Vector3D, 3>> tris;
		const bool queried = QueryTris(w,
			Vector3D(S.Origin.x - 16.f - 2.f, S.Origin.y - 16.f - 2.f, feet - (rising ? 0.f : margin) - 0.25f),
			Vector3D(S.Origin.x + 16.f + 2.f, S.Origin.y + 16.f + 2.f, head + (rising ? margin : 0.f) + 0.25f), tris, nonMesh);

		const float depthMax = margin + 1.f / 64.f;
		bool have = false;
		int bestCls = 0;
		float bestDepth = depthMax, bestGap = 0.f, bestNx = 0.f, bestNy = 0.f;
		if (queried && !tris.empty())
		{
			const float dd = (std::max)(drop, 1.f / 64.f);
			for (const auto& tri : tris)
			{
				const Vector3D n = PhysicsMesh::Cross(tri[1] - tri[0], tri[2] - tri[0]);
				const float n2 = PhysicsMesh::Dot(n, n), nxy = Hyp(n.x, n.y);
				if (n2 == 0.f || !(nxy > 0.f) || std::fabs(n.z) > std::sqrt(n2) * 0.2f)
					continue;
				float nx = n.x / nxy, ny = n.y / nxy;
				const float dist = nx * (S.Origin.x - tri[0].x) + ny * (S.Origin.y - tri[0].y);
				if (dist < 0.f)
				{
					nx = -nx;
					ny = -ny;
				}
				const float sup = 16.f * (std::fabs(nx) + std::fabs(ny));
				const float gap = std::fabs(dist) - sup;
				if (gap < 0.f || gap > 2.f)
					continue;
				const int cls = gap < 0.03205f ? 2 : (gap <= 0.25f ? 1 : 0);
				const float tc = -ny * S.Origin.x + nx * S.Origin.y;
				const float half = sup + 1.f / 32.f;

				for (int k = 0; k < 3; ++k)
				{
					const Vector3D& a = tri[k];
					const Vector3D& b = tri[(k + 1) % 3];
					const float ta = -ny * a.x + nx * a.y, tb = -ny * b.x + nx * b.y;
					if (std::fabs(tb - ta) < 0.001f)
						continue;
					float z0, z1;
					if (!ClipEdge(ta, tb, a.z, b.z, tc - half, tc + half, z0, z1))
						continue;
					const float zEdge = (std::max)(z0, z1);
					const float depths[2] = { rising ? zEdge - feet : feet - zEdge, rising ? zEdge - head : head - zEdge };
					for (const float depth : depths)
					{
						if (depth < -1.f / 64.f || depth > depthMax)
							continue;
						if (cls == 0 && gap > 0.25f * (1.f + depth / dd))
							continue;
						const bool better = !have || cls > bestCls || (cls == bestCls && (depth < bestDepth || (depth == bestDepth && gap < bestGap)));
						if (!better)
							continue;
						have = true;
						bestCls = cls;
						bestDepth = depth;
						bestGap = gap;
						bestNx = nx;
						bestNy = ny;
					}
				}
			}
		}

		if (have && !rising)
		{
			const float sup = 16.f * (std::fabs(bestNx) + std::fabs(bestNy)), half = sup + 1.f / 32.f;
			const float at = -bestNy * S.Origin.x + bestNx * S.Origin.y, plane = bestNx * S.Origin.x + bestNy * S.Origin.y - sup - bestGap;
			const auto onFace = [&](const Vector3D& v) { return std::fabs(bestNx * v.x + bestNy * v.y - plane) <= 0.05f; };
			for (size_t i = 0; i < tris.size() && !s.SlopeTop; ++i)
			{
				const Vector3D n = PhysicsMesh::Cross(tris[i][1] - tris[i][0], tris[i][2] - tris[i][0]);
				const float l = std::sqrt(PhysicsMesh::Dot(n, n)), nz = std::fabs(n.z);
				if (!(nz > 0.2f * l) || !(nz < 0.9995f * l))
					continue;
				for (int k = 0; k < 3; ++k)
				{
					const Vector3D& a = tris[i][k];
					const Vector3D& b = tris[i][(k + 1) % 3];
					const float ta = -bestNy * a.x + bestNx * a.y, tb = -bestNy * b.x + bestNx * b.y, z = (std::max)(a.z, b.z);
					if (onFace(a) && onFace(b) && std::fabs(tb - ta) >= 0.001f && (std::max)(ta, tb) > at - half && (std::min)(ta, tb) < at + half &&
						z <= feet + 1.f / 64.f && z >= feet - depthMax)
						s.SlopeTop = true;
				}
			}
		}

		// 2.3 confirm / probe / ground, or the fallback
		Probe P;
		bool dead = false;
		if (have)
		{
			P.Hit = true;
			P.Nx = bestNx;
			P.Ny = bestNy;
			P.Gap = bestGap;
			P.Mesh = true;
			P.MinGap = bestGap;

			const float e = (std::max)(bestDepth + 1.f, 0.f);
			const float hz0 = rising ? 0.f : -e, hz1 = h + (rising ? e : 0.f);
			const Tr t = Trace(w, Vector3D(S.Origin.x + 0.25f * P.Nx, S.Origin.y + 0.25f * P.Ny, feet),
				Vector3D(S.Origin.x - 2.f * P.Nx, S.Origin.y - 2.f * P.Ny, feet), hz0, hz1);
			float curGap = bestGap;
			bool meshP = true;
			if (!t.Solid && t.Frac > 0.f && t.Frac < 1.f && std::fabs(t.N.z) <= 0.2f && t.N.x * P.Nx + t.N.y * P.Ny > 0.99f)
			{
				const float g = t.Frac * 2.25f - 0.25f + 1.f / 32.f;
				P.Gap = curGap = g;
				P.MinGap = (std::min)(g, bestGap);
				P.Mesh = meshP = t.Mesh;
				if (!meshP)
				{
					const float l = Hyp(t.N.x, t.N.y);
					P.Nx = t.N.x / l;
					P.Ny = t.N.y / l;
				}
			}
			if (nonMesh && meshP)
			{
				const Probe pr = HullProbe8(w, S.Origin, hz0, hz1);
				if (pr.Hit && !pr.Mesh && pr.Gap < curGap)
					P = pr;
			}
			if (!rising && P.Hit && !P.Mesh)
				GroundCheck(w, S.Origin, h, margin, P);
		}
		else
		{
			P = HullProbe8(w, S.Origin, 0.f, h);
			if (!P.Hit && !rising)
			{
				const Tr d = Trace(w, S.Origin, Vector3D(S.Origin.x, S.Origin.y, feet - margin), 0.f, h);
				if (d.Solid)
					dead = true;
				else
				{
					const float ext = (std::max)(margin * d.Frac - 1.f / 32.f, 0.f);
					P = HullProbe8(w, S.Origin, -ext, h);
				}
			}
			if (!dead && P.Hit)
			{
				const float gap0 = P.Gap;
				if (!rising && !P.Mesh)
					GroundCheck(w, S.Origin, h, margin, P);
				if (gap0 > 0.25f && !P.Ground)
					P.Hit = false;
			}
		}

		s.Hit = P.Hit;
		s.Nx = P.Nx;
		s.Ny = P.Ny;
		s.Gap = P.Gap;
		s.MeshPlane = P.Mesh;
		s.GroundFound = P.Ground;
		s.GroundZ = P.GroundZ;
		s.MinGap = P.MinGap;
		if (!P.Hit)
			return false;

		const float nx = P.Nx, ny = P.Ny;
		const float sup = 16.f * (std::fabs(nx) + std::fabs(ny));
		const float W = nx * S.Origin.x + ny * S.Origin.y - sup - P.Gap;
		const float tc = s.T(S.Origin.x, S.Origin.y);
		const auto onPlane = [&](const Vector3D& v) { return std::fabs(nx * v.x + ny * v.y - W) <= 0.05f; };

		// 2.4 rising lines
		if (rising && drop > 0.f && P.Mesh)
		{
			const float half0 = dH + sup + 1.f / 32.f;
			const float m = dH + P.Gap + 0.25f;
			tris.clear();
			QueryTris(w, Vector3D(S.Origin.x - 16.f - m, S.Origin.y - 16.f - m, feet - 1.f / 64.f - 0.25f),
				Vector3D(S.Origin.x + 16.f + m, S.Origin.y + 16.f + m, head + drop + 1.f / 64.f + 0.25f), tris, s.NonMesh);

			for (const auto& tri : tris)
			{
				for (int k = 0; k < 3; ++k)
				{
					const Vector3D& a = tri[k];
					const Vector3D& b = tri[(k + 1) % 3];
					if (!onPlane(a) || !onPlane(b))
						continue;
					const float ta = s.T(a.x, a.y), tb = s.T(b.x, b.y);
					if (std::fabs(tb - ta) < 0.001f)
						continue;
					float z0, z1;
					if (!ClipEdge(ta, tb, a.z, b.z, tc - half0, tc + half0, z0, z1))
						continue;
					const Line e = MakeLine((std::min)(z0, z1), (std::max)(z0, z1), ta, a.z, tb, b.z);
					if (feet - 1.f / 64.f <= e.ZMax && e.ZMax <= feet + drop + 1.f / 32.f)
					{
						AddUnique(s.Leg, s.LegCount, e);
						s.HasLeg = true;
					}
					if (head - 1.f / 32.f <= e.ZMin && e.ZMin <= head + drop + 1.f / 64.f)
					{
						AddUnique(s.Head, s.HeadCount, e);
						s.HasHead = true;
					}
				}
			}
			if (s.LegCount)
				s.LegZ = s.Leg[0].ZMax;
			if (s.HeadCount)
				s.HeadZ = s.Head[0].ZMin;
		}
		// 2.5 falling lines
		else if (!rising && s.Dz > 0.f)
		{
			const float predFeet = feet - s.Dz;
			if (!P.Mesh)
			{
				s.NonMesh = true;
				const float gz = P.GroundZ;
				if (P.Ground && predFeet - 1.f / 32.f <= gz && gz <= feet + 1.f / 64.f)
				{
					s.HasLeg = true;
					s.LegCount = 1;
					s.Leg[0] = Line{};
					s.Leg[0].ZMin = s.Leg[0].ZMax = gz;
					s.LegZ = gz;
				}
			}
			else
			{
				const float tv = s.T(r.Origin.x, r.Origin.y) - tc;
				const float accel = 0.5f * maxSpeed * G1 * f140 / 64.f;
				const float slack = (std::min)(std::fabs(tv) * 64.f + G2, accel) / 64.f;
				const float m = slack + P.Gap + dH + 0.25f;
				tris.clear();
				QueryTris(w, Vector3D(S.Origin.x - 16.f - m, S.Origin.y - 16.f - m, predFeet - 1.f / 32.f - 0.25f),
					Vector3D(S.Origin.x + 16.f + m, S.Origin.y + 16.f + m, head + 1.f / 32.f + 0.25f), tris, s.NonMesh);

				const float half0 = sup + dH + 1.f / 32.f;
				const float predHeadLo = head - s.Dz - 1.f / 64.f;
				const float lim = head - 1.f / 128.f;

				for (const auto& tri : tris)
				{
					for (int k = 0; k < 3; ++k)
					{
						const Vector3D& a = tri[k];
						const Vector3D& b = tri[(k + 1) % 3];
						const Vector3D& prev = tri[(k + 2) % 3];
						if (!onPlane(a) || !onPlane(b))
							continue;
						const float ta = s.T(a.x, a.y), tb = s.T(b.x, b.y);
						if (std::fabs(tb - ta) < 0.001f)
							continue;
						float z0, z1;
						if (!ClipEdge(ta, tb, a.z, b.z, tc - half0, tc + half0, z0, z1))
							continue;
						const float zMax0 = (std::max)(z0, z1), zMin0 = (std::min)(z0, z1);
						float u0 = 0.f, u1 = 0.f;
						const bool w1 = ClipEdge(ta, tb, a.z, b.z, tc - sup, tc + sup, u0, u1);
						const float zMin1 = w1 ? (std::min)(u0, u1) : zMin0;
						// unsure: the narrow window's miss falls back to zMin0 for zMax1 too, as decoded
						const float zMax1 = w1 ? (std::max)(u0, u1) : zMin0;
						const bool horiz = a.z == b.z;

						if (zMax0 >= predFeet - 1.f / 32.f && zMax1 <= feet + 1.f / 64.f)
						{
							const float zl = (std::min)(feet + 1.f / 64.f, zMax0);
							if (!s.HasLeg || zl > s.LegZ)
								s.LegZ = zl;
							s.HasLeg = true;
							Line e = MakeLine(zl, zl, ta, a.z, tb, b.z);
							e.FaceBelow = (std::max)(zl - prev.z, 0.f);
							InsertSorted(s.Leg, s.LegCount, e, horiz);
						}

						if (zMax0 >= predHeadLo && zMin0 <= head + 1.f / 32.f)
						{
							const float zh = zMin0 <= lim ? (std::min)(lim, zMax0) : zMin0;
							if (!s.HasHead)
								s.HeadZ = zh;
							else if (zh <= lim)
							{
								if (s.HeadZ > lim || zh > s.HeadZ)
									s.HeadZ = zh;
							}
							else if (s.HeadZ > lim && zh < s.HeadZ)
								s.HeadZ = zh;

							const bool okNow = zMin1 <= head + 1.f / 32.f;
							const auto crosses = [&](float c) {
								float q0, q1;
								return ClipEdge(ta, tb, a.z, b.z, c - sup, c + sup, q0, q1) && okNow && (std::min)(q0, q1) >= predHeadLo;
							};
							const bool r2 = w1 && crosses(tc + tv);
							const bool r3 = w1 && slack > 0.f && crosses(tc + tv - slack);
							const bool r4 = w1 && slack > 0.f && crosses(tc + tv + slack);
							s.HasHead = s.HasHead || zMin0 >= predHeadLo || r2 || r3 || r4;
							InsertSorted(s.Head, s.HeadCount, MakeLine(zMin0, zMax0, ta, a.z, tb, b.z), horiz);
						}
					}
				}

				const Vector3D from(S.Origin.x + 0.25f * nx, S.Origin.y + 0.25f * ny, feet);
				const Vector3D to(S.Origin.x - (0.5f + P.Gap) * nx, S.Origin.y - (0.5f + P.Gap) * ny, feet);
				if (s.HeadCount > 0 && s.HasHead)
				{
					for (int i = 0; i < s.HeadCount; ++i)
					{
						Line& L = s.Head[i];
						L.HeadClear = 2.f;
						const float top = L.ZMax - feet - 0.125f;
						if (top < 1.f)
							continue;
						const Tr t = Trace(w, from, to, 0.f, top);
						if (t.Solid || !(0.f < t.Frac && t.Frac < 1.f))
							continue;
						const float dn = nx * t.N.x + ny * t.N.y;
						if (dn > 0.99f || (dn > 0.f && std::fabs(t.N.z) > 0.2f))
							L.HeadClear = (std::max)(t.Frac * (P.Gap + 0.75f) - 0.25f + 1.f / 32.f - P.Gap, 0.f);
					}
				}
				if (s.LegCount > 0 && s.HasLeg)
				{
					for (int i = 0; i < s.LegCount; ++i)
					{
						Line& L = s.Leg[i];
						L.LegClear = 2.f;
						const float bot = (std::max)(L.ZMax - feet + 0.125f, 0.f);
						if (bot > h - 1.f)
							continue;
						const Tr t = Trace(w, from, to, bot, h);
						if (t.Solid || !(0.f < t.Frac && t.Frac < 1.f))
							continue;
						const float dn = nx * t.N.x + ny * t.N.y;
						if (dn > 0.99f)
						{
							const float nz = (std::max)(t.N.z, 0.f);
							L.LegClear = (std::max)(t.Frac * (P.Gap + 0.75f) - 0.25f + 1.f / 32.f - P.Gap - (bot + feet - L.ZMax) * (nz / dn), 0.f);
						}
					}
				}
			}
		}

		// 2.6 slide direction
		const Vector3D& v = S.Velocity;
		const float vt = -ny * v.x + nx * v.y;
		bool neg = vt < 0.f;
		const float accelTick = f140 * G1 * maxSpeed / 64.f;
		// unsure: the clone reports no clip planes; a hull sweep over the tick's reach along the slide dir stands in for them
		const auto blocked = [&](float dx, float dy) {
			const float len = (std::fabs(vt) + accelTick) * TICK + 1.f / 32.f;
			const Vector3D& o = start.P.Origin;
			const Tr t = Trace(w, o, Vector3D(o.x + dx * len, o.y + dy * len, o.z), 0.f, h);
			if (t.Solid || !(t.Frac < 1.f))
				return false;
			const float d = dx * t.N.x + dy * t.N.y;
			return d < 0.f && d * d > 0.5f;
		};

		s.SlideOk = std::fabs(vt) >= 5.f;
		if (std::fabs(vt) < 5.f)
		{
			const uint64_t b = s.S->Held;
			const float fwd = ((b & IN_FORWARD) ? 1.f : 0.f) - ((b & IN_BACK) ? 1.f : 0.f);
			const float side = ((b & IN_MOVELEFT) ? 1.f : 0.f) - ((b & IN_MOVERIGHT) ? 1.f : 0.f);
			const float y = s.S->ViewYaw * 0.0174532924f;
			const float c = std::cos(y), sn = std::sin(y);
			const bool keys = fwd != 0.f || side != 0.f;
			const float wx = keys ? fwd * c - side * sn : c;
			const float wy = keys ? fwd * sn + side * c : sn;
			const float tw = -ny * wx + nx * wy;
			if (tw != 0.f)
			{
				const float sg = tw < 0.f ? -1.f : 1.f;
				if (!blocked(sg * -ny, sg * nx))
				{
					s.SlideOk = true;
					neg = tw < 0.f;
				}
			}
		}
		else if (accelTick > std::fabs(vt))
		{
			const float sg = neg ? -1.f : 1.f;
			s.SlideOk = !blocked(sg * -ny, sg * nx);
		}

		const float sg = neg ? -1.f : 1.f;
		const float dx = sg * -ny, dy = sg * nx;
		s.Speed2D = Hyp(v.x, v.y);
		s.VAlong = sg * vt;
		s.VInto = -(nx * v.x + ny * v.y);
		s.SlideYaw = static_cast<float>(std::atan2(static_cast<double>(dy), static_cast<double>(dx)) * 180.0 / 3.14159265358979323846);
		// frame angle a > 0 has to turn the slide dir toward -n (VInto up): CCW of sg * (-ny, nx) is -sg * n, so Side = sg
		s.Side = sg;
		s.VMax = G2;
		s.AccelTick = accelTick;

		const auto ulp = [](float x) { return std::nextafter(x, FLT_MAX) - x; };
		const float ax = std::fabs(S.Origin.x), ay = std::fabs(S.Origin.y), anx = std::fabs(nx), any = std::fabs(ny);
		float k = 1.f;
		if (anx > 0.05f)
			k = (std::min)(ulp(ax) / anx, 1.f);
		if (any > 0.05f)
			k = (std::min)(ulp(ay) / any, k);
		s.HalfUlpN = 0.5f * k;
		s.TolF = 0.5f * (std::max)(ulp(ay) * any, ulp(ax) * anx);
		s.Support = sup;
		return true;
	}
}
