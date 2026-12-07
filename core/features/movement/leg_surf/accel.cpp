#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace LegSurf
{
	namespace
	{
		constexpr double PI = 3.14159265358979323846;
		constexpr float DEG2RAD = 0.0174532924f;
		constexpr double COS90 = 6.123233995736766e-17;
		constexpr double QUARTER = 0.0625;
		constexpr int BUDGET = 47;
		// unsure: the step capacity is read per tick from an obfuscated interface; its default stands in
		constexpr int SLOTS = 32;

		struct Samples
		{
			float Z[17] = {};
			float Gap[17] = {};
			bool Valid[17] = {};
		};

		struct Seg
		{
			int End = 0;
			double GapSim = 0.0, GapModel = 0.0;
			bool Fwd = false, Fixed = false;
		};

		Plan Header(const Plan& p)
		{
			Plan h;
			h.Type = p.Type;
			h.N = p.N;
			h.Fwd0 = p.Fwd0;
			h.Fwd1 = p.Fwd1;
			h.Yaw0 = p.Yaw0;
			h.Yaw1 = p.Yaw1;
			h.Extra[0] = p.Extra[0];
			h.Extra[1] = p.Extra[1];
			h.Duck = p.Duck;
			return h;
		}

		void Push(Plan& p, int cut, float yaw, bool fwd)
		{
			if (p.Count >= 16)
			{
				p.Count = 17;
				return;
			}
			p.Cut[p.Count] = static_cast<uint8_t>(cut);
			p.Yaw[p.Count] = yaw;
			p.Fwd[p.Count] = fwd ? 1 : 0;
			++p.Count;
		}

		struct Accel
		{
			const World& W;
			const Sit& C;
			const Plan& Rp;
			const TickRec& Rr;
			double Cap = 0.0, K = 0.0;
			bool Mode2 = false, CoastFirst = false, Brush = false;
			float GapEnd = 0.f, ZEnd = 0.f, ZLow = 0.f, YawW = 0.f, Sgn = 1.f, GapCutSim = 0.f, OrigSpeed = 0.f;
			double GapCutModel = 0.0, GapEndModel = 0.0;
			double StGap = 0.0, StVy = 0.0, StVx = 0.0;
			double Angle[16] = {};
			Samples S0;
			Samples B[16];
			bool BlockValid[16] = {};
			std::vector<Seg> Segs;
			std::vector<Vector3D> At;
			Plan Work;
			int Counter = 0;

			Accel(const World& w, const Sit& c, const Plan& rp, const TickRec& rr) : W(w), C(c), Rp(rp), Rr(rr) {}

			const Body& Start() const { return C.Base ? *C.Base : *C.S; }

			float GapOf(float x, float y) const
			{
				return C.Nx * (x - C.S->P.Origin.x) + C.Ny * (y - C.S->P.Origin.y) + C.Gap;
			}

			bool Eq(float x, float z) const { return Brush ? std::fabs(x - z) < 1.f / 128.f : x == z; }
			bool Catch(float a, float b) const { return Eq(b, ZEnd) && !Eq(a, ZEnd) && a < b; }

			bool Event(const Samples& s, int i) const
			{
				const float a = s.Z[i], b = s.Z[i + 1];
				return s.Valid[i] && s.Valid[i + 1] && (a >= ZLow || Eq(a, ZLow)) && (Catch(a, b) || (b < ZLow && !Eq(b, ZLow)));
			}

			int FirstEvent(const Samples& s, int from) const
			{
				for (int i = from; i <= 15; ++i)
					if (Event(s, i))
						return i;
				return -1;
			}

			bool IsCatchAt(const Samples& s, int k) const
			{
				return s.Valid[k] && s.Valid[k + 1] && (s.Z[k] >= ZLow || Eq(s.Z[k], ZLow)) && Catch(s.Z[k], s.Z[k + 1]);
			}

			float Speed(const TickRec& r) const
			{
				return C.SlideOk ? cosf(DEG2RAD * C.SlideYaw) * r.Vx + sinf(DEG2RAD * C.SlideYaw) * r.Vy : hypotf(r.Vx, r.Vy);
			}

			float Yaw(double a) const { return Norm180(static_cast<float>(a * C.Side + C.SlideYaw)); }
			double FrameAngle(float yaw) const { return static_cast<double>(C.Side) * Norm180(yaw - C.SlideYaw); }

			// one wish piece of fraction f at frame angle a: half accel, move, half accel
			void Piece(double f, double a, double& g, double& vy, double& vx) const
			{
				const double r = a * PI / 180.0;
				const double c = std::cos(r), s = std::sin(r);
				const double add = Cap - (c * vx + s * vy);
				const double half = K * f * 0.5;
				const double ga = add <= 0.0 ? 0.0 : (std::min)(add, half);
				const double gb = add <= half ? 0.0 : (std::min)(add - half, half);
				g -= vy * f / 64.0 + s * ga * f / 64.0;
				vy += s * (ga + gb);
				vx += c * (ga + gb);
			}

			void Coast(double f, double& g, double vy) const { g -= vy * f / 64.0; }

			double Dgap(double f, double s, double c, double vy, double vx) const
			{
				const double add = Cap - (c * vx + s * vy);
				const double ga = add > 0.0 ? (std::min)(add, K * f * 0.5) : 0.0;
				return vy * f / 64.0 + s * ga * f / 64.0;
			}

			double SolveAngle(double f, double g, double vy, double vx, double target) const
			{
				const double want = g - target;
				const double lo90 = Dgap(f, -1.0, COS90, vy, vx);
				if (want < lo90 || Dgap(f, 1.0, COS90, vy, vx) < want)
					return want < lo90 ? -90.0 : 90.0;
				double lo = -90.0, hi = 90.0;
				for (int i = 0; i < 24; ++i)
				{
					const double mid = (lo + hi) * 0.5;
					const double r = mid * PI / 180.0;
					const double d = Dgap(f, std::sin(r), std::cos(r), vy, vx);
					if (want <= d)
						hi = mid;
					if (d < want)
						lo = mid;
				}
				return hi;
			}

			void Leans(double prevSign, double& first, double& second) const
			{
				const double thr = K * -0.0625 + Cap;
				double plus = 0.0, minus = 0.0;
				if (!(StVx <= thr))
				{
					const double h = std::hypot(StVx, StVy);
					const double ac = std::acos(thr / h);
					const double ap = std::atan2(StVy, StVx) + ac;
					plus = (ap > 0.0 ? ap : 0.0) * 180.0 / PI;
					if (thr < StVx)
					{
						minus = -0.0;
						const double t = std::atan2(-StVy, StVx) + ac;
						if (t > 0.0)
							minus = t * -180.0 / PI;
					}
				}
				first = plus;
				second = minus;
				if (std::fabs(minus) <= std::fabs(plus) && !(std::fabs(minus) >= std::fabs(plus) && prevSign < 0.0))
					std::swap(first, second);
			}

			Samples Sample(const Plan& p) const
			{
				Samples s;
				s.Z[0] = C.S->P.Origin.z;
				s.Gap[0] = C.Gap;
				s.Valid[0] = true;
				float ends[16], yaws[16];
				bool fwds[16];
				const int n = (std::min)(Pieces(p, ends, yaws, fwds), static_cast<int>(At.size()));
				for (int j = 0; j < n; ++j)
				{
					const float t = ends[j] * 16.f;
					const long idx = std::lroundf(t);
					if (idx < 1 || idx > 16 || std::fabs(t - static_cast<float>(idx)) > 0.01f)
						continue;
					s.Z[idx] = At[j].z;
					s.Gap[idx] = GapOf(At[j].x, At[j].y);
					s.Valid[idx] = true;
				}
				return s;
			}

			TickRec Sim(const Plan& p, Samples* smp)
			{
				Plan q = p;
				q.Duck = (Start().Held & IN_DUCK) != 0 || C.S->P.Ducked;
				const TickRec r = SimPlan(W, Start(), q, nullptr, &At);
				if (smp)
					*smp = Sample(q);
				++Counter;
				return r;
			}

			// builder step count: view reset, duck press, one per piece, a wrap step where a yaw jumps past 180
			int Steps(const Plan& p) const
			{
				const bool duck = (Start().Held & IN_DUCK) != 0 || C.S->P.Ducked;
				int n = 1 + (Start().P.Ducked != duck ? 1 : 0);
				float run = 0.f;
				for (int i = 0; i < p.Count; ++i)
				{
					float d = p.Yaw[i] - run;
					if (std::fabs(d) > 180.f)
					{
						++n;
						run = 0.f;
						d = p.Yaw[i];
					}
					run += d != 0.f ? d : FLT_MIN;
					++n;
				}
				return n;
			}

			bool Keep(const TickRec& r) const
			{
				if (!LegAccept(C, r))
					return false;
				if (!(Brush ? std::fabs(r.Origin.z - ZEnd) < 1.f / 128.f : r.Origin.z == ZEnd))
					return false;
				const float g = GapOf(r.Origin.x, r.Origin.y);
				if (!Brush)
					return std::fabs(g - GapEnd) <= 2.f * C.TolF;
				return g <= 0.012f && std::fabs(r.Vx * C.Nx + r.Vy * C.Ny) < 2.f && r.Origin.z >= C.GroundZ;
			}

			bool HasSegEnd(int x) const
			{
				return std::any_of(Segs.begin(), Segs.end(), [&](const Seg& s) { return s.End == x; });
			}

			// the rest of the tick split at catch moments: the cut gap before the first catch, the end gap from it on
			void BuildSegments(int start, const Samples* blk, int want)
			{
				Segs.clear();
				if (start > 15)
					return;
				int pos = 4 * start, e = start - 1;
				const bool lastFwd = Mode2 ? Rp.Fwd1 : Rp.Fwd0;
				for (;;)
				{
					e = (Mode2 && e < 15) ? FirstEvent(*blk, e + 1) : -1;
					const int lo = CoastFirst ? Rp.N : 0;
					const int end = (std::max)((std::max)(e, 0) * 4, lo);
					int last = pos;
					if (pos < end)
					{
						Segs.push_back({ end, GapCutSim, GapCutModel, Rp.Fwd0, CoastFirst });
						last = end;
					}
					if (e < 0 || 4 * e + 4 <= last || (e != want && !BlockValid[e]))
					{
						Segs.push_back({ 64, GapEnd, GapEndModel, lastFwd, false });
						return;
					}
					Segs.push_back({ 4 * e + 4, GapEnd, GapEndModel, lastFwd, false });
					if (e == want)
						return;
					blk = &B[e];
					pos = 4 * e + 4;
					if (pos > 63)
						return;
				}
			}

			bool GapAt(int x, const TickRec& out, const Samples& smp, double& g) const
			{
				if (x >= 64)
				{
					g = GapOf(out.Origin.x, out.Origin.y);
					return true;
				}
				if (!smp.Valid[x / 4])
					return false;
				g = smp.Gap[x / 4];
				return true;
			}

			// builds and sims one plan, model targets corrected by the sim's error, up to 3 sims; probeK < 0 = a final plan
			bool Variant(int p, bool lean, bool fin, double gapRef, double gapTarget, int fillFrom, TickRec& out, Samples& smp, int probeK)
			{
				std::vector<double> segTarget;
				for (const Seg& s : Segs)
					segTarget.push_back(s.GapModel);
				bool ran = false;
				for (int tries = 0;;)
				{
					if (Counter > BUDGET)
						return ran;
					double g = StGap, vy = StVy, vx = StVx;
					Plan P = Header(Rp);
					for (int i = 0; i < p; ++i)
						Push(P, 4 * (i + 1), Yaw(Angle[i]), true);
					int pos = 4 * p;
					double a = Angle[p];
					if (lean)
					{
						if (fin)
							a = SolveAngle(QUARTER, g, vy, vx, gapTarget);
						Push(P, 4 * p + 4, Yaw(a), true);
						Piece(QUARTER, a, g, vy, vx);
						pos = 4 * p + 4;
					}
					for (size_t i = 0; i < Segs.size(); ++i)
					{
						const Seg& s = Segs[i];
						const double f = (s.End - pos) / 64.0;
						double sa = 0.0;
						float yaw = Rp.Yaw0;
						if (!s.Fixed)
						{
							sa = SolveAngle(f, g, vy, vx, segTarget[i]);
							yaw = Yaw(sa);
						}
						Push(P, s.End, yaw, s.Fwd);
						if (s.Fwd)
							Piece(f, sa, g, vy, vx);
						else
							Coast(f, g, vy);
						pos = s.End;
					}
					for (int k = (std::max)(pos / 4, fillFrom); k < 16; ++k)
						Push(P, 4 * (k + 1), YawW + Sgn * (k % 2 == 0 ? 1.f : 2.f), true);
					if (P.Count > 16)
						return ran;
					if (fillFrom == 16 && Steps(P) > SLOTS)
						return ran;

					Work = P;
					if (lean)
						Angle[p] = a;
					out = Sim(P, &smp);
					if (probeK >= 0 ? IsCatchAt(smp, probeK) : (Keep(out) && Speed(out) > OrigSpeed))
						return true;

					bool ok = true;
					double at = 0.0;
					if (fin)
					{
						const double err = GapAt(4 * p + 4, out, smp, at) ? at - gapRef : 0.0;
						ok = std::fabs(err) <= C.TolF;
						gapTarget -= err;
					}
					for (size_t i = 0; i < Segs.size(); ++i)
					{
						if (Segs[i].Fixed)
							continue;
						const double err = GapAt(Segs[i].End, out, smp, at) ? at - Segs[i].GapSim : 0.0;
						ok = ok && std::fabs(err) <= C.TolF;
						segTarget[i] -= err;
					}
					ran = true;
					if (ok || ++tries == 3)
						return true;
				}
			}

			int Run(Plan out[16])
			{
				Cap = C.VMax;
				K = C.AccelTick;
				Mode2 = Rp.Type == 2;
				Brush = !C.MeshPlane && C.GroundFound;
				GapEnd = GapOf(Rr.Origin.x, Rr.Origin.y);
				ZEnd = Rr.Origin.z;
				ZLow = ZEnd + -0.03125f;
				YawW = Norm180(C.SlideYaw);
				Sgn = YawW > 0.f ? -1.f : 1.f;

				Plan seed = Header(Rp);
				for (int i = 0; i < 16; ++i)
					Push(seed, 4 * (i + 1), YawW + Sgn * (i % 2 == 0 ? 1.f : 2.f), true);
				Sim(seed, &S0);

				{
					double g = C.Gap, vy = C.VInto, vx = C.VAlong;
					const double f1 = Mode2 ? Rp.N / 64.0 : 1.0;
					if (Mode2)
					{
						if (Rp.Fwd0)
							Piece(f1, FrameAngle(Rp.Yaw0), g, vy, vx);
						else
							Coast(f1, g, vy);
						GapCutModel = g;
						const double f2 = (64 - Rp.N) / 64.0;
						if (Rp.Fwd1)
							Piece(f2, FrameAngle(Rp.Yaw1), g, vy, vx);
						else
							Coast(f2, g, vy);
						GapEndModel = g;
					}
					else
					{
						GapCutModel = g;
						if (Rp.Fwd0)
							Piece(1.0, FrameAngle(Rp.Yaw0), g, vy, vx);
						else
							Coast(1.0, g, vy);
						GapEndModel = g;
					}
				}

				GapCutSim = GapEnd;
				if (Mode2)
				{
					Sim(Rp, nullptr);
					float ends[16], yaws[16];
					bool fwds[16];
					const int n = (std::min)(Pieces(Rp, ends, yaws, fwds), static_cast<int>(At.size()));
					for (int j = 0; j < n; ++j)
						if (std::fabs(ends[j] - static_cast<float>(Rp.N) * 0.015625f) < 0.001f)
							GapCutSim = GapOf(At[j].x, At[j].y);
				}
				CoastFirst = Mode2 && !Rp.Fwd0;
				OrigSpeed = Speed(Rr);
				StGap = C.Gap;
				StVy = C.VInto;
				StVx = C.VAlong;

				const Samples* cur = &S0;
				bool tried[16] = {};
				float keys[16] = {};
				double prevSign = -1.0;
				int nOut = 0;
				Work = seed;
				for (int p = 0;; ++p)
				{
					const int k = FirstEvent(*cur, p);
					if (k >= 0 && k < 15 && Mode2 && k <= p + 1 && !tried[k])
					{
						tried[k] = true;
						BuildSegments(p, cur, k);
						if ((k == p || HasSegEnd(4 * k)) && HasSegEnd(4 * k + 4))
						{
							TickRec probe;
							Samples smp;
							if (Variant(p, false, false, 0.0, 0.0, k + 1, probe, smp, k) && IsCatchAt(smp, k))
							{
								B[k] = smp;
								BlockValid[k] = true;
							}
						}
					}

					const Samples* blk = cur;
					bool tryExact;
					if (k == p)
					{
						if (BlockValid[p])
							blk = &B[p];
						tryExact = true;
					}
					else
						tryExact = Mode2 && (k == p + 1 || Eq(cur->Z[p + 1], ZLow));
					BuildSegments(p + 1, blk, -1);

					double first = 0.0, second = 0.0;
					Leans(prevSign, first, second);
					const double gapRef = k == p ? GapEnd : GapCutSim;
					const double gapTarget = k == p ? GapEndModel : GapCutModel;
					bool accepted = false;
					for (int t = 0; t < 3 && !accepted; ++t)
					{
						if (Counter > BUDGET)
							return nOut;
						if (t == 0)
							Angle[p] = first;
						else if (t == 1)
						{
							Angle[p] = second;
							if (second == 0.0)
								continue;
						}
						else
						{
							Angle[p] = 0.0;
							if (!tryExact)
								return nOut;
						}

						TickRec res;
						Samples smp;
						if (!Variant(p, true, t == 2, gapRef, gapTarget, 16, res, smp, -1))
							return nOut;
						if (!Keep(res))
							continue;
						const float spd = Speed(res);
						if (spd <= OrigSpeed)
							continue;

						int at = nOut;
						for (; at > 0 && keys[at - 1] < spd; --at)
						{
							out[at] = out[at - 1];
							keys[at] = keys[at - 1];
						}
						out[at] = Work;
						keys[at] = spd;
						++nOut;

						Piece(QUARTER, Angle[p], StGap, StVy, StVx);
						if (smp.Valid[p + 1])
							StGap = smp.Gap[p + 1];
						prevSign = Angle[p] < 0.0 ? -1.0 : 1.0;
						accepted = true;
					}
					if (!accepted || p + 1 >= 16)
						return nOut;
					cur = blk;
				}
			}
		};
	}

	int AccelVariants(const World& w, const Sit& s, const Cand& best, Plan out[16])
	{
		if (!s.S || best.P.Count > 0)
			return 0;
		Accel a(w, s, best.P, best.R);
		const int n = a.Run(out);
		static ULONGLONG last = 0;
		if (n > 0 && MovementInternal::LogEvery(last, 1000))
			MESSAGE_INFO("[leg surf] accel: %d faster variants in %d sims, plan type %d, along %.2f u/s", n, a.Counter, best.P.Type, a.OrigSpeed);
		return n;
	}
}
