#include "leg_surf_internal.h"
#include "../shared/physics/physics.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace LegSurf
{
	namespace
	{
		constexpr double PI = 3.141592653589793;
		constexpr double DT = 1.0 / 64.0;
		constexpr double GCUT = 0.0276437494903803;
		constexpr double BAND_LO = 0.026943750679493;
		constexpr double HOLD = 0.02734375;
		constexpr double WINDOW = 0.046875;

		double R64(double x)
		{
			const double y = 64.0 * x;
			return std::trunc(y + std::copysign(0.49999999999999994, y)) / 64.0;
		}

		struct Slot
		{
			bool Valid = false, Blocked = false;
			Vector3D Pos;
			float Drop = 0.f, Gap = 0.f;
			double Theta = -1.0, Accel = 1.0;
		};

		struct Rec
		{
			int N = 0, Pool = 0, Order = 0, First = 3, Per = 3, Start = 0, K = 0;
			bool FullFirst = false, TwoPiece = false, Force = false, Dead = false, Calibrated = false;
			double G1 = 0.0, A = 0.0, B = 0.0, Step = 0.0, Bias = 0.0;
		};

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

			Engine(const World& w, const Sit& s, const Emit& e, Budget& b, bool nested)
				: w(w), s(s), emit(e), b(b), nested(nested), start(s.Base ? *s.Base : *s.S), S(s.S->P)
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
			int Sim(const Plan& p, TickRec& r)
			{
				r = SimPlan(w, start, p, nullptr, &path);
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
				if (r.Vx == 0.f && r.Vy == 0.f && r.Vz == 0.f)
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

			void Verify(const Plan& p, bool mode1)
			{
				const TickRec r = SimPlan(w, start, p);
				if (mode1)
				{
					b.Used[b.Pool] += 6;
					if (!Pass(r) || (high > 3 && r.Vz > 19.f))
						return;
				}
				// ponytail: mode 0 reuses the mode 1 result (no contact recorder in the clone), cost still +10
				b.Used[b.Pool] += 10;
				if (Pass(r))
					Offer(p, r);
			}

			Slot& Tick(int n)
			{
				Slot& sl = slots[n];
				if (sl.Valid)
					return sl;
				sl.Valid = true;
				sl.Pos = S.Origin;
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

			// smallest angle in [0, tm] whose push reaches `need`, signed
			double Alpha(int n, double sign, double need, double tm)
			{
				double lo = 0.0, hi = tm;
				for (int i = 0; i < 26; ++i)
				{
					const double mid = (lo + hi) * 0.5, got = std::fabs(Reach(n, sign * mid));
					if (need <= got)
						hi = mid;
					else
						lo = mid;
				}
				return sign * hi;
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

			void AddRange(int n, bool gate, double lo, double hi, int start)
			{
				Plan tmp;
				if (gate && !SolveTwoPiece(s, n, GCUT, (lo + hi) * 0.5, tmp))
					return;
				for (const Rec& r : recs)
					if (r.N == n && r.Pool == 0 && r.A == lo && r.B == hi && r.Order == 0)
						return;
				if (!(lo < hi))
					return;
				Rec& r = Push(n, lo, hi, D, 3, 3);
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
				const Plan p = Shaped(r.N, Alpha(r.N, sign, std::fabs(d), tm));
				TickRec e;
				const int i = Sim(p, e);
				const bool eval = EdgeHit(e);
				if (!r.Calibrated)
				{
					r.Calibrated = true;
					r.Bias = static_cast<double>(-((e.Origin.x - s.Pred.x) * s.Nx + (e.Origin.y - s.Pred.y) * s.Ny)) - need;
				}
				if (eval)
					Verify(p, !r.FullFirst);
			}

			void SampleTwo(Rec& r, double target)
			{
				Plan p;
				if (!SolveTwoPiece(s, r.N, r.G1, target, p) && !r.Force)
					return;
				TickRec e;
				int i = Sim(p, e);
				if (i < 0)
					return;
				const double g1 = r.G1 - (static_cast<double>(Gap(path[i])) - r.G1);
				const double t2 = target - (static_cast<double>(Gap(e.Origin)) - target);
				if (!SolveTwoPiece(s, r.N, g1, t2, p) && !r.Force)
					return;
				i = Sim(p, e);
				if (i >= 0 && EdgeHit(e))
					Verify(p, !r.FullFirst);
			}

			// pool 1 hit / fail bookkeeping is head only, not kept
			bool Sample(Rec& r, int maxNew)
			{
				if (r.Dead || !(r.Step > 0.0))
					return false;
				b.Pool = r.Pool;
				const Vector3D from = Tick(r.N).Pos;
				const double tm = Theta(r.N);
				const int N = (std::max)(1, static_cast<int>((r.B - r.A) / r.Step));
				if (N <= r.K)
					return false;
				if (!r.TwoPiece)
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
					if (r.TwoPiece)
						SampleTwo(r, target);
					else
						SampleOne(r, from, tm, target);
				}
				return !r.Dead && r.K < N;
			}

			void Scheduler()
			{
				for (int round = 0;; ++round)
				{
					bool pending = false;
					for (size_t i = 0; i < recs.size(); ++i)
					{
						if (b.Stop)
							return;
						Rec& r = recs[i];
						b.Pool = r.Pool;
						if (r.Dead || b.Used[r.Pool] >= b.Limit[r.Pool])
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

			void Rising()
			{
				for (int n = 0; n <= 46; n += 2)
				{
					if (b.Out())
						break;
					const Slot& sl = Tick(n);
					const bool gate = n > 0 && 0.03125f <= sl.Gap;
					if (sl.Blocked || !(sl.Drop < 0.f))
						continue;
					const double gCut = gate ? GCUT : static_cast<double>(sl.Gap);
					const double lim = (std::min)(0.3, Reach(n, Theta(n)) - g0);
					if (!s.LegFlag)
						continue;
					const float tS = s.T(sl.Pos.x, sl.Pos.y), rise = -sl.Drop;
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

			void Go(const Plan* prev)
			{
				groundLeg = s.GroundFound && !s.MeshPlane && s.LegFlag;
				duck = (s.S->Held & IN_DUCK) != 0 || S.Ducked;
				hullH = S.Ducked ? 54.f : 72.f;
				g0 = Gap(s.Pred);
				D = s.HalfUlpN * 2.0;
				g = w.Rules.Gravity;
				recs.reserve(256);

				if (s.Rising)
					Rising();
				else
				{
					if (s.LegFlag && s.MeshPlane && !groundLeg && s.HasLeg)
						CutSearch();
					if (s.LegFlag && s.MeshPlane)
						HoldGap();
					if (!groundLeg)
						Replay(prev);
					rules = true;
					b.Stop = b.Stop || (nested && emitted >= 1) || (ext && (s.MeshPlane || !s.GroundFound));
					if (groundLeg)
						Ground(prev);
					if (s.LegFlag && !groundLeg)
						RangeJobs();
				}
				Scheduler();
			}
		};
	}

	int CandRuns = 0;

	void Candidates(const World& w, const Sit& s, const Plan* prev, const Emit& emit, Budget& b, bool nested)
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
		e.Go(prev);
	}
}
