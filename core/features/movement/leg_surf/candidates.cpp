#include "leg_surf_internal.h"
#include "angle.h"
#include "../shared/physics/physics.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>

namespace LegSurf
{
	namespace
	{
		constexpr int PROBE_CUTS[] = { 0, 4, 10, 18, 28, 40 }; // RiseProbe: the cuts tried, 64ths after a piece starts
		constexpr int PROBES = static_cast<int>(sizeof(PROBE_CUTS) / sizeof(PROBE_CUTS[0]));

		constexpr double PI = 3.141592653589793;
		constexpr double DT = 1.0 / 64.0;
		constexpr double GCUT = 0.0276437494903803;
		constexpr double BAND_LO = 0.026943750679493;
		constexpr double HOLD = 0.02734375;
		constexpr double WINDOW = 0.046875;

		// deviation: a falling tick's search with no candidate by then ends (of 2000 / 3000). Lab 12-16: the first one comes by 190 in half the
		// searches, 820 in 95 %, and dry ones were half of all work (live: up to 14 ms each); rides -0.4 %, cmds over 8 ms -15 %
		constexpr int DRY_WORK = 1400;

		double R64(double x)
		{
			const double y = 64.0 * x;
			return std::trunc(y + std::copysign(0.49999999999999994, y)) / 64.0;
		}

		struct Slot
		{
			bool Valid = false, Blocked = false;
			Vector3D Pos;
			float HeadZ = 0.f, Drop = 0.f, Gap = 0.f;
			double Theta = -1.0, Accel = 1.0;
			double Catch = 0.0, MaxP = 0.0;
			int Ahead = 0;
			double Score = 0.0;
			bool ZValid = false;
			double ZDrop = 0.0, ZRem = 0.0;
			FirstPiece Coast;
		};

		struct Rec
		{
			int N = 0, Pool = 0, Order = 0, First = 3, Per = 3, Start = 0, K = 0, Hits = 0, Fails = 0;
			bool Side = false, FullFirst = false, TwoPiece = false, Force = false, Dead = false, Calibrated = false;
			double G1 = 0.0, A = 0.0, B = 0.0, Step = 0.0, Bias = 0.0;
			bool Arc = false, ArcInit = false;
			double ThA = 0.0, ThB = 0.0, ArcLen = 0.0;
			double Th[17] = {}, Cum[17] = {};
		};

		struct HeadEntry
		{
			double A = 0.0, B = 0.0;
			bool Flag = false;
			int Type = 0;
			bool Arc = false;
			double ThA = 0.0, ThB = 0.0, ArcLen = 0.0;
		};

		struct HeadTable
		{
			HeadEntry Ent[47][16];
			int Count[48] = {};
			bool Done[48] = {};
			int List[47] = {};
			int ListN = 0;
		};

		struct HeadHit
		{
			bool Hit = false, Past = false;
			double P = 0.0, Along = 0.0, Q = 0.0;
		};

		double Cap15(double d)
		{
			return d > 0.05859375 ? 0.05859375 : (std::max)(0.0, d);
		}

		double Min3(double a, double b, double c)
		{
			double m = HUGE_VAL;
			for (const double v : { a, b, c })
				if (m > v)
					m = v;
			return m;
		}

		double Rnd(double x)
		{
			return std::trunc(x + std::copysign(0.49999999999999994, x));
		}

		float HeadZAt(const Line& l, float t)
		{
			const float dt = l.THi - l.TLo, dz = l.ZHi - l.ZLo;
			if (!(dt > 0.f && dz != 0.f))
				return l.ZLo;
			const float c = l.THi < t ? l.THi : (std::max)(l.TLo, t);
			return dz * ((c - l.TLo) / dt) + l.ZLo;
		}

		float HeadLineZ(const Line& l, float ta, float tb)
		{
			return (std::min)(HeadZAt(l, ta), HeadZAt(l, tb));
		}

		struct LegHit
		{
			double H0 = 0.0, H1 = 0.0;
			bool Flat = false;
			float Zl = 0.f, FaceBelow = 0.f;
		};

		bool Over(const Line& l, float ta, float tb)
		{
			return (std::max)(ta + -0.03125f, l.TLo) <= (std::min)(tb + 0.03125f, l.THi);
		}

		bool Sloped(const Line& l)
		{
			return 0.f < l.THi - l.TLo && l.ZHi - l.ZLo != 0.f;
		}

		float ZAt(const Line& l, float t)
		{
			const float c = l.THi < t ? l.THi : (std::max)(l.TLo, t);
			return (l.ZHi - l.ZLo) * ((c - l.TLo) / (l.THi - l.TLo)) + l.ZLo;
		}

		float LineZ(const Line& l, float ta, float tb)
		{
			return Sloped(l) ? (std::max)(ZAt(l, ta), ZAt(l, tb)) : l.ZLo;
		}

		struct Engine
		{
			const World& w;
			const Sit& s;
			const Emit& emit;
			Budget& b;
			bool nested;
			const Body& start;
			const AirModel::Player& S;

			bool groundLeg = false, duck = false, ext = false, rules = false;
			float hullH = 72.f, g0 = 0.f;
			double D = 0.0, g = 800.0;
			int emitted = 0, high = 0;
			Slot slots[64];
			std::vector<Rec> recs;
			std::vector<Vector3D> path;

			Angle steps[26];             // Alpha: span / 2, / 4, ...
			double stepSpan = NAN;

			std::unique_ptr<HeadTable> head;
			double headBest = 0.0, ghalf = 0.0, wwDepth = 0.0, wwMax = 0.0, wwTheta = 90.0;
			float tO = 0.f, tR = 0.f, sideSign = 1.f;
			int wwIdx = 0;

			HeadTable& H()
			{
				if (!head)
					head = std::make_unique<HeadTable>();
				return *head;
			}

			Engine(const World& w, const Sit& s, const Emit& e, Budget& b, bool nested)
				: w(w), s(s), emit(e), b(b), nested(nested), start(*s.S), S(s.S->P)
			{
			}

			float Gap(const Vector3D& p) const { return s.GapAt(p.x, p.y); }

			float QuantizeZ(float v) const
			{
				if (!w.Quantize)
					return v;
				movement::shared::physics::Coder_t c;
				c.low = w.QLow[2];
				c.high = w.QHigh[2];
				c.scale = w.QScale[2];
				c.inv = w.QInv[2];
				c.bits = w.QBits[2];
				c.flags = w.QFlags[2];
				c.valid = 1;
				return movement::shared::physics::Quantize(&c, v);
			}

			// 0 clear, 1 hit, 2 started solid or no trace
			int Trace(const Vector3D& from, const Vector3D& to, CGameTrace& tr) const
			{
				tr = CGameTrace{};
				const Vector3D mins(-w.HullHalf, -w.HullHalf, 0.f), maxs(w.HullHalf, w.HullHalf, hullH);
				if (!TraceHull(w, from, to, mins, maxs, tr) || TrickCore::StartSolid(tr))
					return 2;
				return tr.Fraction < 1.f ? 1 : 0;
			}

			// the move met something that is not the wall plane. The original traces the clone's in-move records; a trace between
			// our post-collision piece ends never meets the face the move hit, so read the contact off the sim: only a face with
			// nz != 0 changes vz against the coast
			bool EdgeHit(const TickRec& e) const
			{
				return e.Ok && !e.Ended && e.Vz != s.Vz0;
			}

			// cheap sim with piece records (+3); index of the piece that ends at the cut, -1 none
			// draw: only EdgeHit, the origins and a hit's result are read of it
			int Sim(const Plan& p, TickRec& r, bool draw = false)
			{
				r = SimPlan(w, start, p, nullptr, &path, draw ? &s.Vz0 : nullptr, p.Type == 2 && !p.Count && !p.Fwd0 && p.N > 0 && p.N < 64 ? &slots[p.N].Coast : nullptr);
				b.Used[b.Pool] += 3;
				float ends[16], yaws[16];
				bool fwds[16];
				const int count = Pieces(p, ends, yaws, fwds);
				for (int i = 0; i < count; ++i)
					if (std::fabs(ends[i] - p.N * TICK) < 0.001f)
						return i < static_cast<int>(path.size()) ? i : -1;
				return -1;
			}

			TickRec Run(const Plan& p, int cost = 10)
			{
				b.Used[b.Pool] += cost;
				return SimPlan(w, start, p);
			}

			bool Pass(const TickRec& r) const { return s.Rising ? RiseAccept(s, r) : LegAccept(s, r); }

			void StopRule()
			{
				if (!b.Stop && rules)
					b.Stop = (nested && emitted > 0) || (ext && (s.MeshPlane || !s.GroundFound));
			}

			void Offer(const Plan& p, const TickRec& r)
			{
				if (!GlueMode && r.Vx == 0.f && r.Vy == 0.f && r.Vz == 0.f)
					return;
				high += r.Vz > RISE_VZ;
				++emitted;
				Cand c;
				c.P = p;
				c.P.Duck = duck;
				c.R = r;
				c.Head = b.Pool == 1;
				const bool was = b.Stop;
				b.Stop = false;
				const bool stop = emit(c);
				ext = ext || b.Stop;
				b.Stop = was || stop;
				StopRule();
			}

			// known: what Sim just gave for this plan
			TickRec Verify(const Plan& p, bool mode1, const TickRec* known = nullptr)
			{
				const TickRec r = known ? *known : SimPlan(w, start, p);
				if (RiseNearMisses && s.Rising && !nested && r.Ok && !r.Ended && !Pass(r) && RiseNearMisses->size() < 64)
				{
					Cand c;
					c.P = p;
					c.P.Duck = duck;
					c.R = r;
					c.Head = b.Pool == 1;
					RiseNearMisses->push_back(c);
				}
				if (mode1)
				{
					b.Used[b.Pool] += 6;
					if (!Pass(r) || (high > 3 && r.Vz > 19.f))
						return r;
					if (nested && b.Pool == 1)
					{
						Offer(p, r);
						return r;
					}
				}
				// ponytail: mode 0 reuses the mode 1 result (no contact recorder in the clone), cost still +10
				b.Used[b.Pool] += 10;
				if (Pass(r))
					Offer(p, r);
				return r;
			}

			// sampler hit / fail count after a verify; a head record with 8 fails and no hit is dropped
			void Count(Rec& rec, const TickRec& r)
			{
				bool hit = false;
				if (r.Ended || (r.Vx == 0.f && r.Vy == 0.f && r.Vz == 0.f))
					++rec.Fails;
				else if (!r.Ok)
					hit = false;
				else if (s.Rising)
				{
					if (s.Vz0 - r.Vz > 3.f)
						hit = r.Vz <= RISE_VZ;
				}
				else if (r.Vz - s.Vz0 > 3.f)
				{
					const bool a = LegAccept(s, r);
					if (a && r.Vz > 19.f)
						++rec.Fails;
					else
						hit = a;
				}
				rec.Hits += hit;
				rec.Dead = rec.Dead || (rec.Pool == 1 && rec.Hits == 0 && rec.Fails >= 8);
			}

			Slot& Tick(int n)
			{
				Slot& sl = slots[n];
				if (sl.Valid)
					return sl;
				sl.Valid = true;
				sl.Pos = S.Origin;
				sl.HeadZ = S.Origin.z + hullH;
				sl.Drop = s.Dz;
				sl.Gap = s.Gap;
				if (n == 0)
					return sl;

				Plan p;
				p.Type = 2;
				p.N = n;
				p.Yaw1 = 90.f;
				TickRec e;
				const int i = Sim(p, e);
				if (i < 0)
				{
					sl.Blocked = true;
					return sl;
				}
				{
					const double f = 1.0 - n * DT;
					sl.ZDrop = f * (f * ghalf + static_cast<double>(e.Vz)) / 64.0;
					sl.ZRem = e.Aux;
					sl.ZValid = true;
				}

				Vector3D from = S.Origin;
				for (int k = 0; k <= i; ++k)
				{
					CGameTrace tr;
					if (Trace(from, path[k], tr))
					{
						sl.Blocked = true;
						break;
					}
					from = path[k];
				}
				sl.Pos = path[i];
				sl.HeadZ = sl.Pos.z + hullH;
				sl.Drop = sl.Pos.z - e.Origin.z;
				sl.Gap = Gap(sl.Pos);

				if (S.Velocity.z <= 0.f && w.AccelMult == 1.f)
					return sl;

				Plan c;
				c.Type = 2;
				c.N = n;
				c.Fwd1 = true;
				c.Yaw1 = Norm180(static_cast<float>(static_cast<double>(s.Side) * 90.0 + static_cast<double>(s.SlideYaw)));
				c.Yaw0 = Norm180(c.Yaw1 + 90.f);
				Sim(c, e);
				const double f = 1.0 - n * DT;
				const double room = static_cast<double>(s.VMax) - (static_cast<double>(s.VAlong) * 6.123233995736766e-17 + static_cast<double>(s.VInto));
				const double pred = room > 0.0 ? f * DT * (std::min)(room, 0.5 * f * s.AccelTick) : 0.0;
				const double ratio = pred > 1e-9 ? (static_cast<double>(Gap(s.Pred)) - static_cast<double>(Gap(e.Origin))) / pred : 1.0;
				sl.Accel = ratio < 0.5 ? 0.25 : (2.0 < ratio ? 4.0 : 1.0);
				return sl;
			}

			double Theta(int n)
			{
				Slot& sl = Tick(n);
				if (sl.Theta < 0.0)
					sl.Theta = ThetaMax(s, n, sl.Accel);
				return sl.Theta;
			}

			double Reach(int n, double deg)
			{
				const double r = deg * PI / 180.0, c = std::cos(r), sn = std::sin(r);
				const double room = static_cast<double>(s.VMax) - (static_cast<double>(s.VAlong) * c + static_cast<double>(s.VInto) * sn);
				if (!(room > 0.0))
					return 0.0;
				const double f = 1.0 - n * DT;
				return sn * f * DT * (std::min)(room, f * Tick(n).Accel * s.AccelTick * 0.5);
			}

			// side 0: smallest angle in [0, tm] whose push reaches `need`; side 1 (94d43): largest in [tm, 180]. signed
			double Alpha(int n, double sign, double need, double tm, bool side = false)
			{
				double lo = side ? tm : 0.0, hi = side ? 180.0 : tm;
				if (stepSpan != hi - lo)
				{
					stepSpan = hi - lo;
					steps[0] = Angle::Deg(stepSpan * 0.5);
					for (int i = 1; i < 26; ++i)
						steps[i] = steps[i - 1].Half();
				}
				const double f = 1.0 - n * DT, most = f * Tick(n).Accel * s.AccelTick * 0.5, into = sign * s.VInto;
				Angle low = Angle::Deg(lo);
				for (int i = 0; i < 26; ++i)
				{
					const double mid = (lo + hi) * 0.5;
					const Angle m = low.Plus(steps[i]);
					const double room = static_cast<double>(s.VMax) - (static_cast<double>(s.VAlong) * m.C + into * m.S);
					const bool ok = need <= (room > 0.0 ? std::fabs(m.S * f * DT * (std::min)(room, most)) : 0.0); // Reach(n, sign * mid)
					if (ok == side)
					{
						lo = mid;
						low = m;
					}
					else
						hi = mid;
				}
				return sign * (side ? lo : hi);
			}

			Plan Shaped(int n, double a) const
			{
				Plan p;
				const float yaw = Norm180(static_cast<float>(a * static_cast<double>(s.Side) + static_cast<double>(s.SlideYaw)));
				if (n == 0)
				{
					p.Fwd0 = true;
					p.Yaw0 = yaw;
				}
				else
				{
					p.Type = 2;
					p.N = n;
					p.Fwd1 = true;
					p.Yaw1 = yaw;
					p.Yaw0 = Norm180(yaw + 90.f);
				}
				return p;
			}

			bool FindLegLine(int n, LegHit& o, bool mode1)
			{
				const Slot& sl = Tick(n);
				const float tS = s.T(sl.Pos.x, sl.Pos.y), tP = s.T(s.Pred.x, s.Pred.y);
				const float tMin = (std::min)(tP, tS), tMax = (std::max)(tP, tS), half = s.Support;
				const double floor = mode1 ? DT : -DT;
				for (int i = 0; i < (std::min)(s.LegCount, 8); ++i)
				{
					const Line& l = s.Leg[i];
					if (Over(l, tS - half, tS + half))
					{
						const float zS = LineZ(l, tS - half, tS + half);
						const float zP = Over(l, tP - half, tP + half) ? LineZ(l, tP - half, tP + half) : zS;
						const double run = static_cast<double>(l.THi) - static_cast<double>(l.TLo);
						const double cosA = l.ZHi - l.ZLo != 0.f ? run / std::hypot(run, static_cast<double>(l.ZHi - l.ZLo)) : 1.0;
						o.H0 = cosA * (static_cast<double>(sl.Pos.z) - zS);
						o.H1 = cosA * ((static_cast<double>(zP) + sl.Drop) - zS);
						o.Flat = l.ZLo == l.ZHi;
						o.Zl = zS;
						if (!mode1 ? (o.H0 < -0.125 && o.Flat) : static_cast<double>(sl.Pos.z) - zS < DT)
							continue;
					}
					else if (Over(l, tMin - half, tMax + half))
					{
						const float zc = (std::min)(S.Origin.z + 0.015625f, LineZ(l, tMin - half, tMax + half));
						o.H0 = static_cast<double>(sl.Pos.z) - zc;
						o.H1 = sl.Drop;
						o.Flat = false;
						o.Zl = zc;
						if (!(floor <= o.H0))
							continue;
					}
					else
						continue;

					if (o.H0 - o.H1 < WINDOW)
					{
						o.FaceBelow = l.FaceBelow;
						return true;
					}
				}
				return false;
			}

			Rec& Push(int n, double a, double bb, double step, int first, int per, int order = 0)
			{
				Rec r;
				r.N = n;
				r.A = a;
				r.B = bb;
				r.Step = step;
				r.First = first;
				r.Per = per;
				r.Order = order;
				r.FullFirst = groundLeg;
				recs.push_back(r);
				return recs.back();
			}

			// 492280: kind = pool (0 leg, 1 head)
			void AddRange(int n, bool gate, double lo, double hi, int start, int kind = 0, int order = 0)
			{
				Plan tmp;
				if (gate && !SolveTwoPiece(s, n, GCUT, (lo + hi) * 0.5, tmp))
					return;
				for (const Rec& r : recs)
					if (r.N == n && r.Pool == kind && r.A == lo && r.B == hi && r.Order == order)
						return;
				if (!(lo < hi))
					return;
				Rec& r = Push(n, lo, hi, D, 3, 3, order);
				r.Pool = kind;
				r.Start = start;
				if (gate)
				{
					r.TwoPiece = true;
					r.G1 = GCUT;
					r.FullFirst = true;
				}
			}

			void SampleOne(Rec& r, const Vector3D& from, double tm, double target)
			{
				const double need = static_cast<double>(g0) - target, d = need - r.Bias;
				const double sign = d < 0.0 ? -1.0 : 1.0;
				// unsure: the reachability compare is cut in the decomp, read as |need| <= |reach(+-tm)|
				if (std::fabs(Reach(r.N, sign * tm)) < std::fabs(d))
					return;
				const Plan p = Shaped(r.N, Alpha(r.N, sign, std::fabs(d), tm, r.Side));
				TickRec e;
				const int i = Sim(p, e, true);
				const bool eval = EdgeHit(e);
				if (!r.Calibrated)
				{
					r.Calibrated = true;
					r.Bias = static_cast<double>(-((e.Origin.x - s.Pred.x) * s.Nx + (e.Origin.y - s.Pred.y) * s.Ny)) - need;
				}
				if (eval)
					Count(r, Verify(p, !r.FullFirst, &e));
			}

			// 939f0 arc init: 17 points on the end-of-tick reach curve, each insert halves the longest chord
			void ArcInit(Rec& r)
			{
				r.ArcInit = true;
				const Slot& sl = Tick(r.N);
				const double f = r.N * (-1.0 / 64.0) + 1.0;
				const auto P = [&](double th, double& x, double& y)
					{
						const double rad = th * PI / 180.0, c = std::cos(rad), sn = std::sin(rad);
						const double room = static_cast<double>(s.VMax) - (c * s.VAlong + static_cast<double>(s.VInto) * sn);
						x = y = 0.0;
						if (room <= 0.0)
							return;
						const double full = sl.Accel * s.AccelTick * f;
						double h = 0.5 * full;
						if (!(h <= room))
							h = room;
						const double dp = f * (1.0 / 64.0) * h;
						x = sn * dp;
						y = c * dp;
					};
				double px[17], py[17];
				r.Th[0] = r.ThA;
				r.Th[1] = r.ThB;
				P(r.Th[0], px[0], py[0]);
				P(r.Th[1], px[1], py[1]);
				for (int count = 2; count < 17; ++count)
				{
					int best = 0;
					double len = -1.0;
					for (int i = 0; i + 1 < count; ++i)
					{
						const double l = std::hypot(px[i + 1] - px[i], py[i + 1] - py[i]);
						if (l > len)
						{
							len = l;
							best = i;
						}
					}
					for (int i = count; i > best + 1; --i)
					{
						r.Th[i] = r.Th[i - 1];
						px[i] = px[i - 1];
						py[i] = py[i - 1];
					}
					r.Th[best + 1] = (r.Th[best] + r.Th[best + 2]) * 0.5;
					P(r.Th[best + 1], px[best + 1], py[best + 1]);
				}
				r.Cum[0] = 0.0;
				for (int i = 1; i < 17; ++i)
					r.Cum[i] = r.Cum[i - 1] + std::hypot(px[i] - px[i - 1], py[i] - py[i - 1]);
				r.ArcLen = (std::max)(r.Step, r.Cum[16]);
			}

			void SampleArc(Rec& r, double x, int N)
			{
				const double u = x / N * r.Cum[16];
				int i = 0;
				while (i < 15 && r.Cum[i + 1] <= u)
					++i;
				const double span = r.Cum[i + 1] - r.Cum[i];
				const double t = span > 0.0 ? (u - r.Cum[i]) / span : 0.0;
				const Plan p = Shaped(r.N, t * (r.Th[i + 1] - r.Th[i]) + r.Th[i]);
				TickRec e;
				Sim(p, e, true);
				if (EdgeHit(e))
					Count(r, Verify(p, !r.FullFirst, &e));
			}

			void SampleTwo(Rec& r, double target)
			{
				Plan p;
				if (!SolveTwoPiece(s, r.N, r.G1, target, p) && !r.Force)
					return;
				TickRec e;
				int i = Sim(p, e, true);
				if (i < 0)
					return;
				const double g1 = r.G1 - (static_cast<double>(Gap(path[i])) - r.G1);
				const double t2 = target - (static_cast<double>(Gap(e.Origin)) - target);
				if (!SolveTwoPiece(s, r.N, g1, t2, p) && !r.Force)
					return;
				i = Sim(p, e, true);
				if (i >= 0 && EdgeHit(e))
					Count(r, Verify(p, !r.FullFirst, &e));
			}

			bool Sample(Rec& r, int maxNew)
			{
				if (r.Dead || !(r.Step > 0.0))
					return false;
				b.Pool = r.Pool;
				const Vector3D from = Tick(r.N).Pos;
				const double tm = Theta(r.N);
				if (r.Arc && !r.ArcInit)
					ArcInit(r);
				const int N = (std::max)(1, static_cast<int>(r.Arc ? r.ArcLen / r.Step : (r.B - r.A) / r.Step));
				if (N <= r.K)
					return false;
				if (!r.Arc && !r.TwoPiece)
				{
					const double farNeed = (static_cast<double>(g0) - (N * r.Step + r.A)) - r.Bias;
					const double nearNeed = (static_cast<double>(g0) - r.A) - r.Bias;
					if ((0.0 < farNeed && std::fabs(Reach(r.N, tm)) < farNeed) || (nearNeed < 0.0 && std::fabs(Reach(r.N, -tm)) < -nearNeed))
					{
						r.K = N;
						return false;
					}
				}

				int stride = static_cast<int>(N * 0.618033988749895) | 1;
				while (std::gcd(stride, N) != 1)
					stride += 2;
				const int end = (std::min)(r.K + maxNew, N);
				for (; r.K < end; ++r.K)
				{
					if (b.Out() || r.Dead)
						break;
					const int k = r.K;
					unsigned idx;
					switch (r.Order)
					{
					case 1: idx = k; break;
					case 2: idx = N - 1 - k; break;
					case 3: idx = (k & 1) ? N / 2 + k / 2 + 1 : static_cast<unsigned>(N / 2 - k / 2 - 1); break;
					default: idx = static_cast<unsigned>((static_cast<long long>(k + 1) * stride) % N); break;
					}
					if (idx >= static_cast<unsigned>(N))
						continue;
					double jitter = 0.754877666246693 * (k + 1);
					jitter -= std::floor(jitter);
					const double target = r.A + (idx + jitter) * r.Step;
					if (r.Arc)
						SampleArc(r, idx + jitter, N);
					else if (r.TwoPiece)
						SampleTwo(r, target);
					else
						SampleOne(r, from, tm, target);
				}
				return !r.Dead && r.K < N;
			}

			void Scheduler()
			{
				// 924d9 Phase A: side 1 twins of the live plain records, inserted at the front (925e4) so they sample first
				if (GlueMode)
				{
					std::vector<Rec> twins;
					for (const Rec& r : recs)
					{
						if (r.TwoPiece || r.Side || r.Arc || r.Dead)
							continue;
						if (std::any_of(recs.begin(), recs.end(), [&](const Rec& o) { return o.Side && o.N == r.N && o.Pool == r.Pool && o.A == r.A && o.B == r.B; }))
							continue;
						Rec t = r;
						t.Side = true;
						t.K = t.Hits = t.Fails = 0;
						t.Bias = 0.0;
						t.Calibrated = false;
						twins.push_back(t);
					}
					recs.insert(recs.begin(), twins.begin(), twins.end());
				}
				const bool full = nested || GlueMode || s.Rising;
				for (int round = 0;; ++round)
				{
					bool pending = false;
					for (size_t i = 0; i < recs.size(); ++i)
					{
						if (b.Stop)
							return;
						Rec& r = recs[i];
						b.Pool = r.Pool;
						if (r.Dead || b.Used[r.Pool] >= (full || emitted ? b.Limit[r.Pool] : (std::min)(b.Limit[r.Pool], DRY_WORK)))
							continue;
						if (r.Start > round)
						{
							pending = true;
							continue;
						}
						const int m = round == r.Start ? (std::max)(r.First, round ? r.Per : 0) : r.Per;
						if (m > 0)
							pending = Sample(r, m) || pending;
						else if (round == 0 && r.Per > 0)
							pending = true;
					}
					if (!pending)
						return;
				}
			}

			// head line z under the hull at cut n minus the hull top; false: blocked or the line is not under the hull
			bool HeadDz(const Line& l, int n, double& dz)
			{
				const Slot& sl = Tick(n);
				if (sl.Blocked)
					return false;
				const float t = s.T(sl.Pos.x, sl.Pos.y);
				if (!Over(l, t - s.Support, t + s.Support))
					return false;
				dz = static_cast<double>(HeadLineZ(l, t - s.Support, t + s.Support)) - (static_cast<double>(sl.Pos.z) + static_cast<double>(hullH));
				return true;
			}

			// L908-1085 (Head Bounce): per head line still above the head and reached this tick, the first cut whose head top
			// reaches it (bisection over [0, 64)), pool 1
			void HeadCuts(std::vector<int>& cuts)
			{
				const int saved = b.Pool;
				b.Pool = 1;
				for (int i = 0; i < (std::min)(s.HeadCount, 8); ++i)
				{
					if (b.Out())
						break;
					const Line& l = s.Head[i];
					double dz = 0.0;
					if (!HeadDz(l, 0, dz) || !(0.03125 < dz) || !(dz < 0.03125 - static_cast<double>(Tick(0).Drop)))
						continue;
					int lo = 0, hi = 64;
					do
					{
						const int mid = (lo + hi) / 2;
						if (HeadDz(l, mid, dz) && 0.03125 < dz)
							lo = mid;
						else
							hi = mid;
					} while (1 < hi - lo);
					if (hi < 64 && std::find(cuts.begin(), cuts.end(), hi) == cuts.end())
						cuts.push_back(hi);
				}
				b.Pool = saved;
			}

			// deviation: the game cuts the tick itself after a bhop landing (GameCuts), every piece is its own sweep: the push at a line ends
			// where the crossing piece does. First piece of the plan = the gap the push starts from, not only the gap as it comes.
			// Lab 12-15, ledge tops, 784 rises: no landing 502 -> 533 (ducked 271 -> 348), after a landing 357 -> 417 (146 -> 212)
			void PieceFamily(const float* ends, int count)
			{
				struct Try
				{
					int N, Pool;
					double End, G1, Ratio;
					int Fails[4] = {}; // solves out of reach per gap: two and it is left alone
				};
				constexpr double AT_CUT[] = { 0.0, 0.012, 0.020, 0.006 }; // gap when the push starts, 0 = as it comes
				std::vector<Try> tries;
				double from = 0.0;
				for (int j = 0; j < count; from = ends[j++])
				{
					const double end = ends[j];
					const int first = static_cast<int>(std::ceil(from * 64.0 - 1e-4));
					for (int i = 0, n = first; n + 1 <= end * 64.0 && !b.Out() && (!RiseProbe || i < PROBES); ++i, n = RiseProbe ? first + PROBE_CUTS[(std::min)(i, PROBES - 1)] : n + 2)
					{
						const Slot& sl = Tick(n);
						const double f = n * DT, rise = DT * (S.Velocity.z * (end - f) - g * DT * 0.5 * (end * end - f * f));
						if (sl.Blocked || !(rise > 0.0))
							continue;
						const double g1 = 0.03125f <= sl.Gap ? GCUT : static_cast<double>(sl.Gap);
						const float tS = s.T(sl.Pos.x, sl.Pos.y);
						const auto add = [&](double dz, int pool)
							{
								if (!(0.0 < dz && dz < rise))
									return;
								tries.push_back({ n, pool, end, g1, rise / dz - 1.0 });
							};
						if (s.LegFlag)
							for (int i = 0; i < (std::min)(s.LegCount, 8); ++i)
								if (Over(s.Leg[i], tS - s.Support, tS + s.Support))
									add(static_cast<double>(LineZ(s.Leg[i], tS - s.Support, tS + s.Support)) - static_cast<double>(sl.Pos.z), 0);
						double dz = 0.0;
						if (s.HeadFlag)
							for (int i = 0; i < (std::min)(s.HeadCount, 8); ++i)
								if (HeadDz(s.Head[i], n, dz))
									add(dz, 1);
					}
				}
				for (int k = 0; k < 64; ++k)
					for (Try& t : tries)
					{
						b.Pool = t.Pool;
						int& fails = t.Fails[k & 3];
						if (fails >= 2)
							continue;
						if (b.Stop || PastSearchTime())
							return;
						if (b.Used[b.Pool] >= (RiseProbe ? b.Limit[b.Pool] : b.Limit[b.Pool] / 2))
							continue;
						double at = 0.754877666246693 * (k + 1);
						at -= std::floor(at);
						const double g1 = (k & 3) && t.N >= 4 ? AT_CUT[k & 3] : t.G1;
						const double q = t.Ratio * g1, m1 = (std::min)(0.3, q + 0.004), lo = -m1, hi = (std::min)(-0.5 * D, -(std::min)(q - 0.03125, m1));
						Plan p;
						TickRec e;
						if (!SolveTwoPiece(s, t.N, g1, lo + at * (hi - lo), p, t.End))
						{
							++fails;
							continue;
						}
						Sim(p, e, true);
						if (EdgeHit(e))
							Verify(p, false, &e);
					}
			}

			// L900-1547 bounce mode: head cuts first, then 0, 2, ..., 46; leg ranges kind 0, head ranges kind 1
			void Rising()
			{
				std::vector<int> cuts;
				float own[7];
				const int count = GameCuts(w, s.S->Tick + w.Times.Shift, S, own);
				own[count] = 1.f;
				PieceFamily(own, count + 1);
				if (RiseProbe)
					return;
				b.Pool = 0;
				if (count)
					for (int n = static_cast<int>(std::ceil(own[count - 1] * 64.f - 1e-3f)); n <= 62; n += 2)
						cuts.push_back(n);
				if (s.HeadFlag)
					HeadCuts(cuts);
				for (int n = 0; n <= 46; n += 2)
					if (std::find(cuts.begin(), cuts.end(), n) == cuts.end())
						cuts.push_back(n);

				for (const int n : cuts)
				{
					if (b.Out())
						break;
					const Slot& sl = Tick(n);
					const bool gate = n > 0 && 0.03125f <= sl.Gap;
					if (sl.Blocked || !(sl.Drop < 0.f))
						continue;
					const double gCut = gate ? GCUT : static_cast<double>(sl.Gap);
					const double lim = (std::min)(0.3, Reach(n, Theta(n)) - g0);
					const float tS = s.T(sl.Pos.x, sl.Pos.y), rise = -sl.Drop;
					if (s.LegFlag)
						for (int i = 0; i < (std::min)(s.LegCount, 8); ++i)
						{
							const Line& l = s.Leg[i];
							if (!Over(l, tS - s.Support, tS + s.Support))
								continue;
							const double dz = static_cast<double>(LineZ(l, tS - s.Support, tS + s.Support)) - (static_cast<double>(sl.Pos.z) + 0.0);
							if (!(0.0 < dz && dz < rise))
								continue;
							const double q = (-1.0 - sl.Drop / dz) * gCut;
							const double m1 = (std::min)(lim, q + 0.004), m2 = (std::min)(q - 0.03125, m1);
							AddRange(n, gate, -m1, (std::min)(-0.5 * D, -m2), 0);
							AddRange(n, gate, -m2, -0.5 * D, 1);
						}

					// L1438-1540 Head Bounce: the head top meets the line at the plane
					if (!s.HeadFlag || !(n != 0 || sl.Gap < 0.03125f))
						continue;
					for (int i = 0; i < (std::min)(s.HeadCount, 8); ++i)
					{
						double dz = 0.0;
						if (!HeadDz(s.Head[i], n, dz) || !(0.0 <= dz && dz < 0.03125 - static_cast<double>(sl.Drop)))
							continue;
						if (0.03125 <= dz)
						{
							AddRange(n, gate, 2.0 * D, HOLD, 0, 1, 2);
							AddRange(n, gate, 2.0 * D, HOLD, 0, 1, 0);
						}
						if (!(dz < rise))
							continue;
						const double q = 0.0 < dz ? (-1.0 - sl.Drop / dz) * gCut : lim;
						const double m1 = (std::min)(lim, q + 0.004), m2 = (std::min)(q - 0.03125, m1);
						AddRange(n, gate, -m1, (std::min)(-0.5 * D, -m2), 0, 1);
						AddRange(n, gate, -m2, -0.5 * D, 1, 1);
					}
				}
			}

			void CutSearch()
			{
				struct Ent
				{
					int N;
					bool Zchg;
					double Gcut, Hold, Key;
				};
				std::vector<Ent> ents;
				double zErr0 = 0.0, e1 = 0.0;
				for (int n = 0; n <= 16; ++n)
				{
					if (b.Out())
						break;
					const Slot& sl = Tick(n);
					if (sl.Blocked)
						continue;
					LegHit L;
					if (!FindLegLine(n, L, false) || WINDOW <= L.H0)
						continue;
					if (L.H0 <= 0.0)
						break;
					if (!(sl.Pos.z == S.Origin.z || L.H0 < 0.03125))
						continue;

					const double f = n * DT;
					const double room = static_cast<double>(s.VMax) - (static_cast<double>(s.VAlong) * 6.123233995736766e-17 + static_cast<double>(s.VInto));
					const double p1 = room > 0.0 ? f * DT * (std::min)(room, f * s.AccelTick * 0.5) : 0.0;
					const double gcut = n == 0 ? static_cast<double>(s.Gap) : (std::max)(static_cast<double>(s.Gap) - (f * s.VInto * DT + p1), GCUT);
					double dz = 0.0;
					if (L.H0 <= 0.03125)
						dz = (std::min)(0.03125, L.H0 < 0.03125 ? ((0.03125 - gcut) * sl.Drop) / (0.03125 - L.H0) - gcut : 1000.0);
					const double hold = dz > 0.0 ? -0.5 * dz : 0.0;
					if (!(hold < 0.0))
						continue;

					// unsure: z-phase key, formulas exact, meaning inferred (1/64 z rounding with carried remainder)
					if (ents.empty())
					{
						Plan coast;
						TickRec e;
						Sim(coast, e);
						zErr0 = e.Aux;
						double fi = 0.25;
						for (int i = 1; i < 16; ++i)
						{
							const double fx = i * DT;
							const double rm = static_cast<double>(s.VMax) - (static_cast<double>(s.VAlong) * 6.123233995736766e-17 + -0.03125);
							const double push = rm > 0.0 ? DT * fx * (std::min)(rm, fx * s.AccelTick * 0.5) : 0.0;
							if (!(DT * (1.0 - fx) * 0.03125 <= DT * -0.03125 * fx + push))
								continue;
							const double vz = QuantizeZ(static_cast<float>((1.0 - fx) * g * 0.5 * -DT + 0.03125));
							const double x = DT * (vz + g * 0.5 * -DT) + 0.0;
							const double y = DT * (1.0 - fx) * 0.0625 + x - R64(x);
							if (0.0 <= y - R64(y))
							{
								fi = fx;
								break;
							}
						}
						const double vz = QuantizeZ(static_cast<float>((1.0 - fi) * g * 0.5 * -DT + 0.03125));
						e1 = fi * (fi * g * 0.5 * -DT + vz) * -DT * 0.5;
					}
					const double vzq = QuantizeZ(static_cast<float>((1.0 - f) * g * 0.5 * -DT + 0.03125));
					const double r0 = DT * (1.0 - f) * 0.0625 + zErr0;
					const double r1 = DT * (vzq + g * 0.5 * -DT) - R64(r0) + r0;
					const double r2 = DT * (1.0 - f) * 0.0625 - R64(r1) + r1;
					ents.push_back({ n, sl.Pos.z != S.Origin.z, gcut, hold, std::fabs(r2 - R64(r2) - e1) });
				}

				std::stable_sort(ents.begin(), ents.end(), [](const Ent& a, const Ent& c)
					{
						return a.Zchg != c.Zchg ? !a.Zchg : a.Key < c.Key;
					});

				if (b.Stop)
					return;
				for (const Ent& e : ents)
				{
					if (b.Used[b.Pool] >= b.Limit[b.Pool])
						break;
					const double lo = D * -0.5 + e.Hold, hi = D * 0.5 + e.Hold;
					if (lo < hi)
					{
						Rec& r = Push(e.N, lo, hi, D, 1, 0);
						r.Force = true;
						if (e.N != 0)
						{
							r.TwoPiece = true;
							r.G1 = e.Gcut;
							r.FullFirst = true;
						}
						const int before = b.Used[0];
						Sample(recs.back(), 1);
						recs.back().Dead = true;
						if (nested && 9 < b.Used[0] - before)
							break;
					}
					if (b.Stop)
						break;
				}
			}

			void HoldGap()
			{
				static const int cuts[3] = { 8, 4, 16 };
				static const double kmult[3] = { 0.5, 0.25, 0.75 };
				bool found = false;
				for (int pass = 0; pass < 2; ++pass)
				{
					int kCount = 3;
					double base = HOLD;
					if (pass == 1)
					{
						if (found || 0.02734375f <= s.Gap)
							break;
						base = s.Gap;
						kCount = 1;
					}
					for (int n : cuts)
					{
						const double d = (1.0 - n * DT) * 0.0195 * DT, tolHold = d * 0.25;
						for (int k = 0; k < kCount; ++k)
						{
							const double target = pass ? static_cast<double>(s.Gap) : -d * kmult[k] + HOLD;
							double aim = target;
							for (int attempt = 0; attempt < 3; ++attempt)
							{
								if (b.Out())
									return;
								Plan p;
								double atCut = 0.0;
								if (!WishAngle(s, n, aim, 0.0195, p, &atCut, nullptr) || atCut <= base)
									break;
								found = true;
								const TickRec r = Run(p);
								if (Pass(r))
									Offer(p, r);
								if (!LegAccept(s, r))
									break;
								const double err = static_cast<double>(Gap(r.Origin)) - target;
								const double tol = pass ? static_cast<double>(s.TolF) : tolHold;
								if (std::fabs(err) <= tol || (std::max)(2.0 * s.TolF, 0.0004) < std::fabs(err))
									break;
								aim -= err;
							}
						}
					}
				}
			}

			void Replay(const Plan* prev)
			{
				if (!prev || b.Out())
					return;
				Plan p;
				p.Type = prev->Type;
				p.N = prev->N;
				p.Fwd0 = prev->Fwd0;
				p.Fwd1 = prev->Fwd1;
				p.Yaw0 = prev->Yaw0;
				p.Yaw1 = prev->Yaw1;
				p.Extra[0] = prev->Extra[0];
				p.Extra[1] = prev->Extra[1];
				const TickRec r = Run(p);
				if (Pass(r))
					Offer(p, r);
			}

			// deviation, surf glue only: 1-2/64 keeper presses and short brakes no family reaches; first, so the sink stops on a hang
			void HangFamily()
			{
				b.Pool = 0;
				const double back = s.VAlong < 0.f ? -1.0 : 1.0;
				const auto offer = [&](const Plan& p)
					{
						const TickRec r = Run(p);
						if (Pass(r))
							Offer(p, r);
					};
				// press k/64 at frame angle `a`, then coast: stop dead in the coast with what the press left
				const auto press = [&](int k, double a)
					{
						Plan p = Shaped(0, a);
						p.Type = 2;
						p.N = k;
						p.Fwd0 = true;
						p.Fwd1 = false;
						p.Yaw1 = p.Yaw0;
						offer(p);
					};
				if (s.Speed2D < 1.f)
				{
					// from a stop only a 1/64 press keeps the catch (2/64 catches in the press, the coast then drops)
					for (const int k : { 1, 2 })
						for (const double lean : { 0.0, 30.0, -30.0, 60.0, -60.0 })
						{
							if (b.Out() || (k == 2 && !(s.Speed2D > 0.5f)))
								return;
							press(k, 90.0 + back * lean);
						}
					return;
				}
				// brake piece first (both accel halves land in it), aimed to leave a small into-wall speed for the catch
				if (s.Speed2D < s.AccelTick)
					for (const double into : { 0.15, 0.3, 0.6 })
					{
						const double da = -s.VAlong, di = into - s.VInto;
						const double a = std::atan2(di, da) * 57.29577951308232;
						const int k0 = static_cast<int>(Rnd(std::hypot(da, di) / (s.AccelTick / 64.0)));
						for (const int k : { k0, k0 - 1, k0 + 1 })
						{
							if (b.Out())
								return;
							if (1 <= k && k <= 63)
								press(k, a);
						}
					}
				if (!(s.Speed2D < 0.5f * s.AccelTick))
					return;
				// stop dead sees the brake piece's first accel half only
				const int mid = 64 - static_cast<int>(Rnd(s.Speed2D / (0.5 * s.AccelTick / 64.0)));
				for (const int n : { mid, mid - 1, mid + 1 })
					for (const double lean : { 2.0, 5.0, 10.0 })
					{
						if (b.Out())
							return;
						if (0 <= n && n <= 63)
							offer(Shaped(n, 90.0 + back * (90.0 - lean)));
					}
			}

			// ground-only ledge: queue + try cuts at n (no mesh plane, walkable top past the face)
			void CutCandidates(int n)
			{
				const Slot& sl = Tick(n);
				const double dz = static_cast<double>(sl.Pos.z) - static_cast<double>(s.GroundZ);
				if (sl.Blocked || !(0.0 < dz) || !(dz - sl.Drop < WINDOW))
					return;
				const double gs = (sl.Drop / dz + -1.0) * static_cast<double>(-sl.Gap);

				if (0.012f < sl.Gap)
				{
					const double tm = Theta(n);
					double lo = static_cast<double>(g0) - Reach(n, tm), hi = gs;
					if (lo < gs)
					{
						for (int it = 0;; ++it)
						{
							if (b.Out())
								break;
							const double target = it ? (hi + lo) * 0.5 : lo;
							const double need = static_cast<double>(g0) - target, sign = need < 0.0 ? -1.0 : 1.0;
							const double a = std::fabs(need) <= std::fabs(Reach(n, sign * tm)) ? Alpha(n, sign, std::fabs(need), tm) : sign * tm;
							const Plan p = Shaped(n, a);
							const TickRec r = Run(p);
							if (Pass(r))
								Offer(p, r);
							double nlo = target, nhi = hi;
							if (r.Ok && !r.Ended)
							{
								const float gr = Gap(r.Origin);
								if (it == 0 || gr < 0.006f)
								{
									if (0.006f <= gr)
										break;
								}
								else
								{
									nhi = target;
									nlo = lo;
								}
							}
							lo = nlo;
							hi = nhi;
							if (6 < it || hi <= lo)
								break;
						}
					}
				}

				if (n == 0 && sl.Gap <= 0.012f)
				{
					const double tm = Theta(0);
					double lo = gs + -0.009, hi = (std::min)(static_cast<double>(g0), gs + 0.009), saved = 0.0;
					bool found = false, now = false;
					for (int it = 0; it < 7 && !now; ++it)
					{
						if (b.Out())
							break;
						const double target = it ? (lo + hi) * 0.5 : hi;
						const double need = static_cast<double>(g0) - target, sign = need < 0.0 ? -1.0 : 1.0;
						if (std::fabs(Reach(0, sign * tm)) < std::fabs(need))
						{
							lo = target;
							continue;
						}
						const double a = Alpha(0, sign, std::fabs(need), tm);
						const TickRec r = Run(Shaped(0, a), 6);
						const float gr = Gap(r.Origin), vn = r.Vx * s.Nx + s.Ny * r.Vy;
						if (0.012f < gr || 2.f <= vn)
						{
							hi = target;
							continue;
						}
						lo = target;
						if (!LegAccept(s, r) || RISE_VZ < r.Vz || S.Origin.z + 0.0078125f <= r.Origin.z)
							continue;
						if (!s.MeshPlane && s.GroundFound)
						{
							if (2.f <= std::fabs(vn))
								continue;
							const bool ok = s.GroundZ <= r.Origin.z;
							if (ok)
								saved = a;
							found = found || ok;
							now = it == 0 && ok;
						}
						else
						{
							const bool ok = gr - s.Gap == 0.f;
							if (ok)
								saved = a;
							found = found || ok;
							now = it == 0 && ok;
						}
					}
					if (found && !b.Out())
						Verify(Shaped(0, saved), false);
				}

				if (gs + -0.0012 < s.HalfUlpN * 2.0 + gs)
					Push(n, gs + -0.0012, s.HalfUlpN * 2.0 + gs, s.HalfUlpN, 0x100000, 0, 2);
				Push(n, gs + -0.009, gs + 0.009, 0.0005, 0x100000, 0, 3);
				const double deep = static_cast<double>(g0) - Reach(n, Theta(n));
				if (deep < gs + -0.009)
					Push(n, deep, gs + -0.009, 0.002, 0x100000, 0);
			}

			void Ground(const Plan* prev)
			{
				const size_t before = recs.size();
				CutCandidates(0);
				for (size_t i = before; i < recs.size(); ++i)
				{
					if (b.Out())
						break;
					Sample(recs[i], recs[i].First);
					recs[i].Dead = true;
				}
				Replay(prev);
				if (!b.Out())
				{
					const Plan coast;
					const TickRec r = Run(coast);
					if (Pass(r))
						Offer(coast, r);
				}
				for (int n = 8; n <= 40; n += 8)
					CutCandidates(n);
			}

			void RangeJobs()
			{
				b.Pool = 0;
				const bool legLine = s.MeshPlane && s.HasLeg;
				for (int n = 0; n <= 46; ++n)
				{
					if (b.Out())
						break;
					const size_t before = recs.size();
					const Slot& sl = Tick(n);
					LegHit L;
					if ((!legLine || FindLegLine(n, L, false)) && !sl.Blocked)
						Jobs(n, sl, L, legLine);
					if (nested)
						for (size_t i = before; i < recs.size(); ++i)
						{
							if (b.Out())
								break;
							Sample(recs[i], (std::min)(recs[i].First, 8));
							recs[i].Dead = true;
						}
				}
			}

			void Jobs(int n, const Slot& sl, LegHit& L, bool legLine)
			{
				const double maxPush = Reach(n, Theta(n));
				if (!(legLine && WINDOW <= L.H0))
				{
					if (-0.03125 - D < D * -0.5)
						Push(n, -0.03125 - D, D * -0.5, D, 3, 6);
					const double lim = 0.3 < maxPush - g0 ? -0.3 : -(maxPush - g0);
					if (lim < -0.03125 - D)
						Push(n, lim, -0.03125 - D, D, 3, 3);
				}
				if (legLine && !FindLegLine(n, L, true))
					return;
				if (D + D < BAND_LO)
					Push(n, D + D, BAND_LO, D, 3, 6);

				double hiA = HOLD, hiB = HOLD;
				if (legLine)
				{
					const float gap = sl.Gap;
					if (0.03125f <= gap && (L.H0 + -0.03125) * static_cast<double>(gap + -0.02734375f) < L.H1 * static_cast<double>(gap + -0.03125f))
						return;
					const double den = (std::max)(0.0, L.H0) + hullH;
					hiA = (std::min)((1.0 - L.H1 / den) * gap, HOLD);
					hiB = (std::min)((1.0 - L.H1 / (den + L.FaceBelow)) * gap, HOLD);
				}
				const double half = s.HalfUlpN;
				if (BAND_LO < half * 2.0 + HOLD)
					Push(n, BAND_LO, half * 2.0 + HOLD, half, 8, 8);
				const double lo = half * -12.0 + hiA, hi = (std::min)(BAND_LO - half, half * 4.0 + hiB);
				if (lo < hi)
					Push(n, lo, hi, half, 8, 8);
			}

			// ---- head side (pool 1): HeadCutPlan fc90 + a76c0 / a7230 / a7040, HeadBlock, HeadArcRecords, PrevPlanHead + WallWalk ----

			struct HeadCtx
			{
				const Slot* Sl = nullptr;
				const Line* L = nullptr;
				double F = 1.0, LineZ = 0.0, Hd = 0.0, K = 1.0, Q278 = 0.0, G = 0.0;
				bool Sloped = false, Quant = false;
				int EndMode = 0;
			};

			HeadHit HeadEval(const HeadCtx& c, double th) const
			{
				HeadHit o;
				const double rad = th * PI / 180.0, cs = std::cos(rad), sn = std::sin(rad);
				const double room = static_cast<double>(s.VMax) - (cs * s.VAlong + sn * s.VInto);
				const double mag = room > 0.0 ? c.F / 64.0 * (std::min)(room, c.F * c.Sl->Accel * s.AccelTick * 0.5) : 0.0;
				o.P = sn * mag - g0;
				o.Along = cs * mag;
				double lz = c.LineZ;
				if (c.Sloped)
				{
					const float tE = static_cast<float>(sideSign * (o.Along + 0.0) + tR);
					if (!Over(*c.L, tE - s.Support, tE + s.Support))
						return o;
					lz = HeadLineZ(*c.L, tE - s.Support, tE + s.Support);
				}
				if (c.Hd <= 0.0)
					return o;
				const double a = lz - (static_cast<double>(c.Sl->HeadZ) - c.Sl->Drop);
				if (a <= 0.0 || o.P <= 0.0)
					return o;
				const double dIn = o.P + c.G, dzT = a + c.Hd;
				const double len = std::sqrt(dzT * dzT + dIn * dIn * c.K);
				o.Q = c.G * (a / c.Hd);
				const double r = o.Q - o.P;
				o.Past = r < 0.0;
				double dq = 1.0;
				if (c.Quant)
				{
					const double v = dIn / len;
					const double Z = (v * (1.0 / 32.0) * c.F / 64.0 + v * v * (std::max)(0.0, c.Q278 - c.Sl->ZRem) + c.Sl->ZRem + c.Sl->ZDrop) * 64.0;
					dq = Rnd(Z) - Rnd(64.0 * -static_cast<double>(c.Sl->Drop));
				}
				const double tol = dq * (c.G / c.Hd) / 64.0 + ((dIn * c.G * c.K + dzT * c.Hd) * (1.0 / 32.0)) / (len * c.Hd);
				bool hit = r >= 0.0 && (r <= tol || (c.L->HeadClear < 2.f && (std::max)(0.0, (std::min)(static_cast<double>(c.L->HeadClear), o.Q) - 0.05859375) <= o.P));
				if (c.EndMode == 1)
					hit = !hit && r >= 0.0;
				o.Hit = hit;
				return o;
			}

			double HeadRefine(const HeadCtx& c, double hit, double miss) const
			{
				for (int it = 0; it < 16 && std::fabs(hit - miss) > 0.002; ++it)
				{
					const double mid = (hit + miss) * 0.5;
					if (HeadEval(c, mid).Hit)
						hit = mid;
					else
						miss = mid;
				}
				return hit;
			}

			void HeadRange(int n, Slot& sl, double pMax, double pMin, double lo, double hi, double clr, double num, double den)
			{
				HeadTable& T = H();
				const double hi2 = (std::min)(pMax, hi), lo2 = (std::max)(pMin, lo);
				if (hi2 <= lo2)
					return;
				int& cnt = T.Count[n];
				if (cnt == 16)
					return;
				bool dup = false;
				for (int k = 0; k < cnt && !dup; ++k)
					dup = T.Ent[n][k].A == lo2 && T.Ent[n][k].B == hi2 && T.Ent[n][k].Type == 0;
				if (!dup)
				{
					HeadEntry& e = T.Ent[n][cnt++];
					e = HeadEntry{};
					e.A = lo2;
					e.B = hi2;
				}
				sl.Score = (std::max)(sl.Score, Min3(num / den, 1.0, (hi2 - lo2) / (32.0 * D)));
				headBest = (std::max)(headBest, sl.Score);
				sl.Catch = (std::max)(sl.Catch, Cap15((std::min)(pMax, hi) - (std::max)(0.0, (std::min)(clr, hi) - 0.05859375)));
				sl.MaxP = (std::max)(sl.MaxP, hi2);
			}

			void HeadMain(int n, Slot& sl, const Line& L, int i, double* Hh, double lineZ, double u, bool sloped, int modes, double pMax)
			{
				HeadTable& T = H();
				const float wd = s.Support;
				const double f = 1.0 + n * (-1.0 / 64.0);
				const double dt = L.THi - L.TLo, dz = L.ZHi - L.ZLo;
				const double k = dt > 0.0 ? (dz / dt) * (dz / dt) + 1.0 : 1.0;
				Hh[i] = static_cast<double>(sl.HeadZ) - lineZ;
				const double h = static_cast<double>(sl.HeadZ) - lineZ;
				const double q278 = (sl.ZRem - sl.Drop) - sl.ZDrop;
				const bool quant = sl.ZValid && std::fabs(q278) <= 0.0079125;
				double zTop = lineZ;
				if (sloped)
				{
					const double R = f * f * s.AccelTick * sl.Accel / 64.0;
					const float lo = static_cast<float>((std::min)(tR - R, tR + R) - wd), hi = static_cast<float>((std::max)(tR - R, tR + R) + wd);
					if (!Over(L, lo, hi))
						return;
					zTop = (std::max)(HeadZAt(L, lo), HeadZAt(L, hi));
				}
				if (!(h > 0.0))
					return;
				if (!(static_cast<double>(sl.HeadZ) - sl.Drop < zTop && pMax > 0.0))
					return;

				HeadCtx c;
				c.Sl = &sl;
				c.L = &L;
				c.F = f;
				c.LineZ = lineZ;
				c.Hd = h;
				c.K = k;
				c.Q278 = q278;
				c.G = sl.Gap;
				c.Sloped = sloped;
				c.Quant = quant;
				const double thn = Theta(n);
				for (int m = 0; m < modes; ++m)
				{
					const int side = m & 1;
					c.EndMode = m >> 1;
					double lo, hi;
					if (side == 0)
					{
						if (!(-90.0 < thn))
							continue;
						lo = -90.0;
						hi = thn;
					}
					else
					{
						if (!(thn < 270.0))
							continue;
						lo = thn;
						hi = 270.0;
					}
					const double step = (hi - lo) / 24.0;
					bool found = false;
					int prevCls = 1;
					double loMiss = 0.0, upMiss = 0.0, firstHit = 0.0, lastHit = 0.0;
					for (int j = 0; j < 25; ++j)
					{
						const double th = lo + step * j;
						const HeadHit r = HeadEval(c, th);
						const int cls = r.Hit ? 1 : 2 * static_cast<int>(r.Past);
						if (r.Hit)
						{
							upMiss = j == 24 ? th : th + step;
							if (found)
								lastHit = th;
							else
							{
								loMiss = j == 0 ? th : th - step;
								found = true;
								firstHit = lastHit = th;
							}
						}
						else if (prevCls != 1 && prevCls != cls)
						{
							double np = r.Past ? th - step : th, pe = r.Past ? th : th - step;
							for (int bb = 0; bb < 16; ++bb)
							{
								const double mid = (np + pe) * 0.5;
								const HeadHit e = HeadEval(c, mid);
								if (e.Hit)
								{
									upMiss = (std::max)(np, pe);
									if (found)
										lastHit = mid;
									else
									{
										loMiss = (std::min)(np, pe);
										found = true;
										firstHit = lastHit = mid;
									}
									break;
								}
								if (e.Past)
									pe = mid;
								else
									np = mid;
							}
						}
						prevCls = cls;
					}
					if (!found)
						continue;
					if (loMiss != firstHit)
						firstHit = HeadRefine(c, firstHit, loMiss);
					if (upMiss != lastHit)
						lastHit = HeadRefine(c, lastHit, upMiss);
					double thA = firstHit, thB = lastHit;
					if (side == 0)
						std::swap(thA, thB);
					const double st = (thB - thA) * 0.125;
					double pj[9], aj[9], qj[9];
					for (int j = 0; j <= 8; ++j)
					{
						const HeadHit e = HeadEval(c, thA + st * j);
						pj[j] = e.P;
						aj[j] = e.Along;
						qj[j] = e.Q;
					}
					double seg = 0.0;
					for (int j = 1; j <= 8; ++j)
						seg += std::hypot(pj[j] - pj[j - 1], aj[j] - aj[j - 1]);
					int& cnt = T.Count[n];
					if (cnt == 16)
						continue;
					double pmin = 1e9, pmax = -1e9;
					for (int j = 0; j <= 8; ++j)
					{
						pmin = (std::min)(pmin, pj[j]);
						pmax = (std::max)(pmax, pj[j]);
					}
					const bool flag = k > 2.0 || c.EndMode == 1;
					const double arcLen = (std::max)(D, seg);
					const int type = side + 1;
					bool dup = false;
					for (int e = 0; e < cnt && !dup; ++e)
						dup = T.Ent[n][e].Arc && T.Ent[n][e].ThA == thA && T.Ent[n][e].ThB == thB;
					if (!dup)
					{
						HeadEntry& e = T.Ent[n][cnt++];
						e.A = pmin;
						e.B = pmax;
						e.Flag = flag;
						e.Type = type;
						e.Arc = true;
						e.ThA = thA;
						e.ThB = thB;
						e.ArcLen = arcLen;
					}
					if (flag || (type == 2 && !GlueMode))
						headBest = (std::max)(headBest, sl.Score);
					else
					{
						double qmax = 0.0;
						for (int j = 0; j <= 8; ++j)
							qmax = (std::max)(qmax, qj[j]);
						sl.Score = (std::max)(sl.Score, Min3(h / u, 1.0, arcLen / (32.0 * D)));
						headBest = (std::max)(headBest, sl.Score);
						const double d = (std::min)(pMax, qmax) - (std::max)(0.0, (std::min)(static_cast<double>(L.HeadClear), qmax) - 0.05859375);
						sl.Catch = (std::max)(sl.Catch, Cap15(d));
						sl.MaxP = (std::max)(sl.MaxP, pmax);
					}
				}
			}

			void HeadCutPlan(int n)
			{
				HeadTable& T = H();
				if (T.Done[n])
					return;
				T.Done[n] = true;
				const int savedPool = b.Pool;
				b.Pool = 1;
				Slot& s0 = Tick(0);
				const double reach0 = Reach(0, Theta(0));
				const double g0f = g0;
				Slot& sl = Tick(n);
				if (!sl.Blocked)
					HeadCut(n, sl, s0, reach0, g0f);
				b.Pool = savedPool;
			}

			void HeadCut(int n, Slot& sl, Slot& s0, double reach0, double g0f)
			{
				const double thn = Theta(n);
				const double pMax = Reach(n, thn) - g0, pMin = Reach(n, -thn) - g0;
				if (n == 0 && s.MeshPlane && !s0.ZValid)
				{
					Plan c;
					c.Yaw0 = c.Yaw1 = 0.f;
					TickRec e;
					Sim(c, e);
					s0.ZDrop = (static_cast<double>(e.Vz) + ghalf) / 64.0;
					s0.ZRem = e.Aux;
					s0.ZValid = true;
				}
				if (!s.MeshPlane)
				{
					if (n < 16)
						HeadRange(n, sl, pMax, pMin, 0.0, 0.15, 0.0, 1.0, 1.0);
					return;
				}

				double Hh[8] = {}, DZ[8] = {};
				const float wd = s.Support;
				const float tS = s.T(sl.Pos.x, sl.Pos.y);
				const int count = (std::min)(s.HeadCount, 8);
				for (int i = 0; i < count; ++i)
				{
					const Line& L = s.Head[i];
					Hh[i] = static_cast<double>(sl.HeadZ) - L.ZMin;
					const float tMin = (std::min)(tO, tR), tMax = (std::max)(tO, tR);
					const int modes = ((tMin - wd < L.TLo && L.TLo < tMax + wd) || (tMin - wd < L.THi && L.THi < tMax + wd)) ? 4 : 2;
					const double dt = L.THi - L.TLo, dz = L.ZHi - L.ZLo;
					if (!(dz == 0.0 || dt <= 0.0))
					{
						const double sl2 = dz / dt * sideSign;
						if (sl2 * s.VAlong / (sl2 * sl2 + 1.0) < -19.0)
						{
							Hh[i] = -1.0;
							continue;
						}
					}
					const bool sloped = L.ZMax != L.ZMin;
					if (!sloped)
					{
						HeadMain(n, sl, L, i, Hh, L.ZMin, 1.0 / 64.0, false, modes, pMax);
						continue;
					}
					if (Over(L, tS - wd, tS + wd))
					{
						const double lineZ = HeadLineZ(L, tS - wd, tS + wd);
						if (Over(L, tR - wd, tR + wd) && Over(L, tO - wd, tO + wd))
							DZ[i] = static_cast<double>(HeadLineZ(L, tR - wd, tR + wd)) - HeadLineZ(L, tO - wd, tO + wd);
						const double ratio = s.VRef > 0.f && s.VAlong > 1.f ? static_cast<double>(s.VRef) / s.VAlong : 1.0;
						const double slopeV = dt > 0.0 ? dz / dt * sideSign * s.VMax / 64.0 : 0.0;
						const double X = (std::max)(slopeV, ratio * DZ[i]);
						const double u = X > 0.03125 ? 0.0625 : (std::max)(0.0, X) + 0.03125;
						HeadMain(n, sl, L, i, Hh, lineZ, u, true, modes, pMax);
					}
					else
					{
						const double d = static_cast<double>(sl.HeadZ) - L.ZMin;
						if (!sl.Blocked && 0.0 < d && d < sl.Drop)
						{
							const double q = (sl.Drop / d + -1.0) * sl.Gap;
							HeadRange(n, sl, pMax, pMin, (std::max)(0.0, (std::min)(static_cast<double>(L.HeadClear), q) - 0.05859375), q, L.HeadClear, d, 1.0 / 64.0);
						}
					}
				}

				if (sl.Catch > 0.0)
				{
					const double cap0 = sl.Catch, f = 1.0 + n * (-1.0 / 64.0);
					double acc = 0.0, ff = f * ghalf;
					for (int kk = 0;; ++kk)
					{
						sl.Ahead = kk;
						for (int i = 0; i < count; ++i)
						{
							const double drop = (ghalf + ff) / 64.0 + DZ[i], hh = Hh[i];
							if (0.0 < hh && hh < drop)
							{
								const double qf = (drop / hh + -1.0) * s.Gap;
								const double d = (std::min)(reach0 - g0f, qf) - (std::max)(0.0, (std::min)(static_cast<double>(s.Head[i].HeadClear), qf) - 0.05859375);
								acc = (std::max)(acc, Cap15(d));
							}
							Hh[i] = hh - drop;
						}
						ff += ghalf * 2.0;
						if (!(kk < 7 && acc <= 0.0))
							break;
					}
					sl.Catch = (std::min)(acc, cap0);
				}
			}

			Rec HeadRec(int n, const HeadEntry& e) const
			{
				Rec r;
				r.N = n;
				r.Pool = 1;
				r.A = -e.B;
				r.B = -e.A;
				r.Step = D;
				r.First = r.Per = r.Start = 0;
				r.Arc = e.Arc;
				r.ThA = e.ThA;
				r.ThB = e.ThB;
				r.ArcLen = e.ArcLen;
				return r;
			}

			// L3961-4209
			void HeadBlock()
			{
				if (!s.HeadFlag)
					return;
				HeadTable& T = H();
				T.ListN = 0;
				b.Pool = 1;
				for (int n = 0; n != 47; ++n)
				{
					if (b.Out())
						break;
					HeadCutPlan(n);
					const int cnt = T.Count[n];
					if (nested)
					{
						for (int k = 0; k < cnt; ++k)
						{
							if (b.Out())
								break;
							const HeadEntry& e = T.Ent[n][k];
							if (e.Type == 2 && !GlueMode)
								continue;
							Rec r = HeadRec(n, e);
							r.Side = e.Type == 2;
							Sample(r, 32);
						}
					}
					else if (cnt > 0)
						T.List[T.ListN++] = n;
				}
				std::sort(T.List, T.List + T.ListN, [&](int a, int c)
					{
						const Slot& A = slots[a];
						const Slot& B = slots[c];
						const bool ga = A.Score >= 1.0, gb = B.Score >= 1.0;
						if (ga != gb)
							return ga;
						if (A.Catch != B.Catch)
							return A.Catch > B.Catch;
						if (A.Ahead != B.Ahead)
							return A.Ahead < B.Ahead;
						if (A.MaxP != B.MaxP)
							return A.MaxP < B.MaxP;
						return a < c;
					});
				if (T.ListN <= 0)
					return;
				const int n0 = T.List[0];
				for (int k = 0; k < T.Count[n0]; ++k)
				{
					const HeadEntry& e = T.Ent[n0][k];
					if (e.Flag || e.Type == 2)
						continue;
					Rec r = HeadRec(n0, e);
					r.First = 0x100;
					r.Per = 0x20;
					if (!e.Arc)
					{
						if (!(e.B > e.A))
							continue;
						r.FullFirst = groundLeg;
					}
					recs.push_back(r);
				}
			}

			// L4602-5473; B = the surf glue side 1 record right after its side 0 one (eb0d), no rank / late / type 2 skip
			void HeadArcRecords()
			{
				if (!head || head->ListN <= 0)
					return;
				HeadTable& T = *head;
				for (int rank = 0; rank < T.ListN; ++rank)
				{
					const int n = T.List[rank];
					for (int k = 0; k < T.Count[n]; ++k)
					{
						const HeadEntry& e = T.Ent[n][k];
						const bool a = !((rank == 0 && !e.Flag) || e.Type == 2);
						const bool twin = GlueMode && !nested && e.Type != 1;
						if (!a && !twin)
							continue;
						Rec r = HeadRec(n, e);
						r.Per = 0x20;
						r.Start = e.Flag ? 2 : 1;
						if (!e.Arc)
						{
							if (!(e.A < e.B))
								continue;
							r.FullFirst = groundLeg;
						}
						if (a)
							recs.push_back(r);
						if (twin)
						{
							r.Side = true;
							recs.push_back(r);
						}
					}
				}
			}

			bool WallOk() const
			{
				return !b.Stop && b.Used[b.Pool] < b.Limit[b.Pool];
			}

			// 496720
			bool WallWalk(double Dk, int count)
			{
				const Slot& sl = Tick((std::max)(wwIdx, 0));
				float lastDepth = 0.f;
				for (int i = 0;;)
				{
					if (!WallOk())
						return false;
					double fr = 0.754877666246693 * (i + 1);
					fr -= std::floor(fr);
					const double d = Dk - (fr + i) * D;
					if (d <= 0.0 || d > wwMax)
						return false;
					const double need = d + g0, sign = need < 0.0 ? -1.0 : 1.0;
					if (!(std::fabs(need) > std::fabs(Reach(wwIdx, sign * wwTheta))))
					{
						Plan p = Shaped(wwIdx, Alpha(wwIdx, sign, std::fabs(need), wwTheta));
						TickRec e;
						const int i0 = Sim(p, e);
						const int j = i0 + 1;
						if (j < static_cast<int>(path.size()) && !(i0 < 0 && wwIdx > 0))
						{
							const float depth = -((e.Origin.x - S.Origin.x) * s.Nx + (e.Origin.y - S.Origin.y) * s.Ny + s.Gap);
							if (depth != lastDepth)
							{
								lastDepth = depth;
								CGameTrace tr;
								if (Trace(sl.Pos, path[j], tr) == 1 && tr.Normal.x * s.Nx + tr.Normal.y * s.Ny < 0.f)
								{
									if (wwIdx == 0)
									{
										p.Extra[0] = depth;
										p.Extra[1] = static_cast<float>(wwDepth);
									}
									const int before = emitted;
									Verify(p, true, &e);
									if (emitted > before)
										return true;
								}
							}
						}
					}
					if (++i == count)
						return false;
				}
			}

			// L3255-3599
			void PrevPlanHead(const Plan& P)
			{
				if (!(s.HeadFlag && s.MeshPlane && !b.Stop && b.Used[b.Pool] < b.Limit[b.Pool] && s.Gap < 0.03125f))
					return;
				const int savedPool = b.Pool, savedHead = b.Used[1];
				b.Pool = 1;
				PrevPlanSweep(P);
				b.Pool = savedPool;
				if (!nested)
					b.Used[1] = savedHead;
			}

			void PrevPlanSweep(const Plan& P)
			{
				double best = 0.0;
				float zBest = 0.f;
				const Slot& s0 = Tick(0);
				for (int j = 0; j < (std::min)(s.HeadCount, 8); ++j)
				{
					const Line& L = s.Head[j];
					if (L.ZLo != L.ZHi)
						continue;
					const double d = static_cast<double>(s0.HeadZ) - static_cast<double>(L.ZMin);
					if (0.0 < d && d < s.Dz && (best == 0.0 || d < best))
					{
						best = d;
						zBest = L.ZMin;
					}
				}
				int idx = best <= 0.0 ? -1 : 0;
				const double thr = s.Gap < 0.015625f ? 0.01953125 : 0.03515625;
				double dHead = best;
				if (thr < best)
				{
					int lo = 1, hi = 46;
					do
					{
						const int mid = static_cast<int>(static_cast<unsigned>(lo + hi) >> 1);
						if (static_cast<double>(Tick(mid).HeadZ) - zBest <= thr)
							hi = mid;
						else
							lo = mid + 1;
					} while (lo < hi);
					const Slot& ss = Tick(lo);
					const double dd = static_cast<double>(ss.HeadZ) - zBest;
					dHead = dd;
					if (ss.Blocked || dd <= 0.00390625 || thr < dd || static_cast<double>(ss.Drop) <= dd || static_cast<float>(D) < std::fabs(ss.Gap - s.Gap))
						idx = -1;
					else
						idx = lo;
				}

				const Slot& ss = Tick((std::max)(idx, 0));
				double dMax = 0.0;
				wwTheta = 90.0;
				if (idx >= 0)
				{
					wwTheta = Theta(idx);
					dMax = (std::min)(Reach(idx, wwTheta) - g0, (static_cast<double>(ss.Drop) / dHead + -1.0) * ss.Gap);
				}
				wwMax = dMax;
				wwIdx = idx;
				if (!(D < dMax))
					return;

				const double W = 48.0 * D;
				wwDepth = 0.0;
				if (!(idx == 0 && P.Type == 1 && P.Fwd0 && P.Extra[0] > 0.f))
				{
					for (int k = 0; k <= 4; ++k)
					{
						if (!WallOk())
							break;
						const double Dk = std::ldexp(dMax, -k);
						if (WallWalk(Dk, 48))
							break;
						wwDepth = Dk - W;
					}
					return;
				}

				const double e14 = P.Extra[0];
				const double e18 = P.Extra[1] > 0.f ? (std::min)(dMax, static_cast<double>(P.Extra[1])) : 0.0;
				wwDepth = e18;
				const double top = e18 > 0.0 ? e18 : dMax;
				if (top - e14 > 2.0 * W)
				{
					const double x = e18 > 0.0 ? (e14 + e18) * 0.5 : (std::min)(dMax, 2.0 * e14);
					if (WallWalk(x, 48))
						return;
					if (WallOk())
						wwDepth = x - W;
				}
				else if (e18 > 0.0 && dMax - e18 > 2.0 * W && (s.Tick & 7) == 0)
				{
					wwDepth = 0.0;
					if (WallWalk((std::min)(dMax, 2.0 * e18), 48))
						return;
					wwDepth = e18;
				}
				if (WallOk())
					WallWalk((std::min)(wwDepth > 0.0 ? wwDepth : dMax, e14 + 0.5 * W), 96);
			}

			void Go(const Plan* prev, double* prepass)
			{
				groundLeg = s.GroundFound && !s.MeshPlane && s.LegFlag;
				duck = (s.S->Held & IN_DUCK) != 0 || S.Ducked;
				hullH = S.Ducked ? 54.f : 72.f;
				g0 = Gap(s.Pred);
				D = s.HalfUlpN * 2.0;
				g = w.Rules.Gravity;
				ghalf = g * 0.5 / 64.0;
				tO = s.T(S.Origin.x, S.Origin.y);
				tR = s.T(s.Pred.x, s.Pred.y);
				{
					const float a = s.SlideYaw * 0.0174532924f;
					sideSign = -std::cos(a) * s.Ny + std::sin(a) * s.Nx >= 0.f ? 1.f : -1.f;
				}
				recs.reserve(256);

				// L848-893: head scores of cuts 0..8 only (the caller's budget is 0)
				headBest = 0.0;
				if (prepass)
				{
					if (s.HeadFlag)
					{
						HeadCutPlan(0);
						if (!(S.Velocity.z <= 0.f && w.AccelMult == 1.f))
							for (int n = 1; n <= 8; ++n)
							{
								if (slots[n - 1].Accel > 1.0)
									break;
								HeadCutPlan(n);
							}
					}
					*prepass = headBest;
				}

				if (s.Rising)
					Rising();
				else
				{
					// deviation: the keeper of a hang (in the verify only from < 1 u/s); Interium's families cannot hold from rest
					if (GlueMode && s.LegFlag && (!nested || s.Speed2D < 1.f))
						HangFamily();
					if (s.LegFlag && s.MeshPlane && !groundLeg && s.HasLeg)
						CutSearch();
					if (s.LegFlag && s.MeshPlane)
						HoldGap();
					if (!groundLeg)
					{
						if (prev)
							PrevPlanHead(*prev);
						Replay(prev);
					}
					rules = true;
					b.Stop = b.Stop || (nested && emitted >= 1) || (ext && (s.MeshPlane || !s.GroundFound));
					if (groundLeg)
						Ground(prev);
					HeadBlock();
					if (s.LegFlag && !groundLeg)
						RangeJobs();
					HeadArcRecords();
				}
				Scheduler();
			}
		};
	}

	int CandRuns = 0;
	bool GlueMode = false;
	std::vector<Cand>* RiseNearMisses = nullptr;
	bool RiseProbe = false;

	void Candidates(const World& w, const Sit& s, const Plan* prev, const Emit& emit, Budget& b, bool nested, double* prepass)
	{
		++CandRuns;
		if (!s.S)
			return;
		b.Used[0] = b.Used[1] = 0;
		b.Pool = 0;
		Engine e(w, s, emit, b, nested);
		// the caller's stop byte (set by the emit callback) only counts once the stop rules are live
		e.ext = b.Stop;
		b.Stop = false;
		e.Go(prev, prepass);
	}
}
