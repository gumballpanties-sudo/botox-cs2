#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace LegSurf
{
	SolveStats LastSolve;
	SolveLine LastLine;
	AirStuckStats LastAirStuck;

	namespace
	{
		constexpr float DEG2RAD = 0.0174532924f;
		constexpr float MESH_GATE = 0.25f;
		constexpr int SEARCH_BUDGET = 2000;
		constexpr int ACQUIRE_COST = 30;
		constexpr int NESTED_CAP = 600;
		constexpr int LOOK_TICKS = 5;
		constexpr int NEVER = 9;
		constexpr int MEMO_SLOTS = 32;
		constexpr double DEAD = -5.0;
		constexpr double SKIPPED = -6.0;

		struct SeedPlan
		{
			bool Valid = false;
			int Tick = 0;
			Plan P;
		} Seed;

		// st+0x1b9: the seed came from an air stuck pick
		bool AsPrev = false;

		struct AsOn
		{
			AsOn() { AsMode = true; }
			~AsOn() { AsMode = false; }
		};

		struct Kept
		{
			Cand C;
			float Key = 0.f;
		};

		struct Entry
		{
			Plan P;
			TickRec R;
			Score S;
			bool Head = false;
		};

		struct Memo
		{
			bool Head = false;
			Vector3D Origin;
			float Vx = 0.f, Vy = 0.f, Vz = 0.f, Aux = 0.f;
			double Value = 0.0;
			bool Indirect = false, Inconclusive = false;
		};

		using KeepGoing = std::function<bool(double)>;

		int Bucket(double s)
		{
			return static_cast<int>(std::floor(s * 8.0));
		}

		bool Better(const Score& a, const Score& b)
		{
			if (a.Bad != b.Bad)
				return !a.Bad;
			if (Bucket(a.Value) != Bucket(b.Value))
				return a.Value > b.Value;
			return a.Speed > b.Speed;
		}

		// the cache keeps the plan header only, as the original's 0x1c bytes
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
			return h;
		}

		Plan Coast()
		{
			Plan p;
			p.Yaw0 = p.Yaw1 = FLT_MIN;
			return p;
		}

		Sit MakeSit(const Body* s, const Body* base)
		{
			Sit k;
			k.S = s;
			k.Base = base;
			k.Tick = s->Tick;
			return k;
		}

		bool Dead(const Body& m)
		{
			return !m.Ok || m.P.OnGround || !m.Walk || m.P.Velocity.z > RISE_VZ;
		}

		// solver L162-209 / 823b0 / LookAhead: leg and head mode of a sit; true = the search may run
		bool Flags(Sit& s, bool leg, bool head)
		{
			const bool noGeom = !s.MeshPlane && !s.GroundFound;
			s.LegFlag = leg && (s.HasLeg || noGeom);
			s.HeadFlag = head && (s.HasHead || noGeom) && s.Gap < BAND;
			return s.HeadFlag || (s.LegFlag && (s.Gap < BAND || (s.MeshPlane ? s.Gap < MESH_GATE : s.GroundFound)));
		}

		// LookAhead per-tick switches: p5 / p6, p10 (sit+0x2b0 = the solver's along speed)
		struct Look
		{
			bool Leg = false, Head = false;
			float VRef = 0.f;
		};

		// one game tick of the plan from the sit's start (the live body when S is the duck twin)
		Body Run(const World& w, const Sit& s, Plan p, TickRec* rec = nullptr)
		{
			const Body& start = s.Base ? *s.Base : *s.S;
			p.Duck = (start.Held & IN_DUCK) != 0 || s.S->P.Ducked;
			Body end = start;
			const TickRec r = SimPlan(w, start, p, &end);
			end.Held = start.Held;
			end.FwdNow = start.FwdNow;
			end.LeftNow = start.LeftNow;
			end.ViewYaw = start.ViewYaw;
			end.Tick = start.Tick + 1;
			end.Ok = end.Ok && r.Ok;
			if (r.Ended)
				end.P.OnGround = true;
			if (rec)
				*rec = r;
			return end;
		}

		// the hold filler of a tick nothing catches on: commit when the wall allows, else coast
		Body Filler(const World& w, Body& m, bool acquired, Sit& k, int& work)
		{
			Plan q = Coast();
			if (acquired && k.SlideOk)
			{
				Cand io;
				if (Commit(w, k, io))
					q = io.P;
			}
			++work;
			return Run(w, MakeSit(&m, nullptr), q);
		}

		// 487170: up to 5 ticks on from m, each with a nested search; 1 - i = a hold i ticks later, 0.5 = a catch only, -5 = dead
		double Future(const World& w, Body m, const Plan* first, bool isHead, const Look& look, int& work, int& budget, bool& indirect, bool& inconclusive, const KeepGoing& keepGoing)
		{
			double best = 0.0;
			bool followed = false;
			int base = 0;
			Plan prevFound;
			for (int i = 0; i < LOOK_TICKS; ++i)
			{
				if (budget < 1)
				{
					inconclusive = inconclusive || i == 0;
					return followed ? best - base : DEAD;
				}
				const double ub = 1.0 - (followed ? base : i);
				if (!keepGoing(ub))
					return ub;
				if (Dead(m))
					return followed ? best - base : DEAD;

				Sit k = MakeSit(&m, nullptr);
				work += 2;
				budget -= ACQUIRE_COST;
				const bool ok = Acquire(w, k);
				k.VRef = look.VRef;
				double got = 0.0;
				bool partial = false, complete = false, found = false;
				Plan foundPlan;
				// unsure: a tick where no gate passes is read as "no catch, filler" (the decomp keeps stale locals there)
				if (ok && Flags(k, look.Leg, look.Head))
				{
					const bool mesh = k.MeshPlane;
					double pre = 0.0;
					if (k.HeadFlag && mesh && ((isHead && i == 0) || !k.LegFlag))
					{
						Budget pb;
						pb.Limit[0] = pb.Limit[1] = 0;
						Candidates(w, k, nullptr, [](const Cand&) { return false; }, pb, true, &pre);
					}
					const bool want = (k.LegFlag || (k.HeadFlag && !mesh)) && pre < 1.0;
					const int cap = (std::min)(NESTED_CAP, budget);
					int used = 0;
					if (want && budget > 0)
					{
						Sit k2 = k;
						k2.HeadFlag = k.HeadFlag && !mesh;
						const Plan* seed = i == 0 ? first : (followed ? &prevFound : nullptr);
						Budget nb;
						nb.Limit[0] = nb.Limit[1] = cap;
						// unsure: nested finder rules are obfuscated; first emitted = the catch followed, a hold stops it
						Candidates(w, k2, seed, [&](const Cand& c) -> bool
							{
								if (!found)
								{
									found = true;
									foundPlan = c.P;
								}
								if (!IsHold(k2, c.R))
									return false;
								complete = true;
								foundPlan = c.P;
								return true;
							}, nb, true);
						used = nb.Used[0] + nb.Used[1];
						pre = (std::max)(pre, complete ? 1.0 : (found ? 0.5 : 0.0));
						partial = found && !complete;
					}
					if (!inconclusive)
						inconclusive = want && !complete && used >= cap && budget < NESTED_CAP && i == 0;
					budget -= used;
					got = (std::max)(pre, 0.0);
				}
				// deviation: a held tick (no fall, in the band) has no leg line, Commit keeps it: count it as a hold, not a dead tick
				else if (ok && look.Leg && k.SlideOk && (k.MeshPlane || k.GroundFound) && k.Dz == 0.f && k.Gap >= 0.f && k.GapAt(k.Pred.x, k.Pred.y) < BAND)
					got = 1.0;

				if (got >= 1.0 || (got > 0.0 && !partial))
				{
					indirect = got >= 1.0 && followed;
					return followed ? (std::max)(best, got) - base : got - i;
				}
				if (partial && i != LOOK_TICKS - 1)
				{
					if (!followed)
					{
						best = got;
						base = i;
					}
					++work;
					m = Run(w, k, foundPlan);
					prevFound = foundPlan;
					followed = true;
					continue;
				}
				if (followed)
					return best - base;
				if (partial)
					return got - i;
				m = Filler(w, m, ok, k, work);
				followed = false;
			}
			return DEAD;
		}

		// 823b0: a catch from this body this tick (acquire, leg gate, a nested search; callback b4b40)
		bool TrySurf(const World& w, const Body& at, bool leg, bool head, int& work, int& budget, const Plan* prev = nullptr)
		{
			if (budget <= 0)
				return false;
			Sit st = MakeSit(&at, nullptr);
			work += 2;
			budget -= ACQUIRE_COST;
			if (!Acquire(w, st))
				return false;
			if (!Flags(st, leg, head))
				return false;
			Budget nb;
			nb.Limit[0] = nb.Limit[1] = (std::min)(budget, NESTED_CAP);
			bool found = false;
			Candidates(w, st, prev, [&](const Cand& c) -> bool
				{
					found |= c.R.Vz <= RISE_VZ;
					return found;
				}, nb, true);
			budget -= nb.Used[0] + nb.Used[1];
			return found;
		}

		// 482060: ticks of commit hold until a catch is there (9 = never within 8)
		int TicksUntilCatch(const World& w, const Body& start, bool leg, bool head, int& work, int& budget, Body& at)
		{
			at = start;
			for (int t = 1; t < NEVER; ++t)
			{
				if (budget < 1 || Dead(at))
					return NEVER;
				if (TrySurf(w, at, leg, head, work, budget))
					return t;
				Sit st = MakeSit(&at, nullptr);
				work += 2;
				budget -= ACQUIRE_COST;
				const bool ok = Acquire(w, st);
				at = Filler(w, at, ok, st, work);
			}
			return NEVER;
		}

		struct Search
		{
			const World& W;
			const Body& Prim;
			Sit& Ctx;
			Budget B;
			float RefSpeed = 0.f;
			double UlpTol = 0.0;
			bool Flat = true;
			Look Lk;
			int Count = 0, Evals = 0, Skipped = 0, LookBudget = SEARCH_BUDGET, Work = 0;
			std::vector<Entry> Queue;
			std::vector<Memo> Memos;
			Score Best;
			Cand BestRec;

			Search(const World& w, const Body& prim, Sit& ctx) : W(w), Prim(prim), Ctx(ctx) {}

			bool Perfect() const
			{
				return !Best.Bad && !Best.Indirect && Best.Value >= 1.0 - UlpTol && Best.Speed >= RefSpeed - 0.03125f;
			}

			float SpeedOf(const TickRec& r) const
			{
				return Ctx.SlideOk ? cosf(DEG2RAD * Ctx.SlideYaw) * r.Vx + sinf(DEG2RAD * Ctx.SlideYaw) * r.Vy : hypotf(r.Vx, r.Vy);
			}

			// unsure: the bound functor is obfuscated; read as "an upper bound this low cannot beat the best any more"
			bool CanBeat(const Score& s, double ub) const
			{
				if (Count == 0)
					return true;
				Score up = s;
				up.Value = ub;
				return Better(up, Best);
			}

			void Take(const Cand& c, const Score& s)
			{
				BestRec = c;
				Best = s;
			}

			// ad870: memo of 32 end states, else a 5-tick future
			void Lookahead(const Plan& p, const TickRec& r, bool isHead, Score& s)
			{
				const Memo* hit = nullptr;
				for (const Memo& m : Memos)
				{
					if (m.Head == isHead && m.Origin.x == r.Origin.x && m.Origin.y == r.Origin.y && m.Origin.z == r.Origin.z && m.Vx == r.Vx && m.Vy == r.Vy && m.Vz == r.Vz && m.Aux == r.Aux)
					{
						hit = &m;
						break;
					}
				}

				if (hit)
				{
					s.Value = hit->Value;
					s.Indirect = hit->Indirect;
					s.Inconclusive = hit->Inconclusive;
				}
				else
				{
					++Evals;
					++Work;
					const Body start = Run(W, Ctx, p);
					s.Value = Future(W, start, &p, isHead, Lk, Work, LookBudget, s.Indirect, s.Inconclusive, [&](double ub) { return CanBeat(s, ub); });
					B.Stop = B.Stop || (Evals >= 4 && LookBudget < 1);
					if (static_cast<int>(Memos.size()) < MEMO_SLOTS)
					{
						Memo m;
						m.Head = isHead;
						m.Origin = r.Origin;
						m.Vx = r.Vx;
						m.Vy = r.Vy;
						m.Vz = r.Vz;
						m.Aux = r.Aux;
						m.Value = s.Value;
						m.Indirect = s.Indirect;
						m.Inconclusive = s.Inconclusive;
						Memos.push_back(m);
					}
				}
				s.Bad = s.Bad || (s.Value <= 0.0 && s.Speed < RefSpeed - 3.f);
			}

			// adb80: true = perfect, candidates stop
			bool Evaluate(const Cand& c, bool lazy)
			{
				const TickRec& r = c.R;
				if (r.Vz > RISE_VZ)
					return false;

				Score s;
				s.Speed = SpeedOf(r);
				// a NaN speed breaks the sort's ordering
				if (!std::isfinite(s.Speed))
					return false;
				s.Bad = RefSpeed >= 10.f && s.Speed < 0.5f * RefSpeed;
				s.Value = 1.0;

				bool held;
				if (c.P.Type == 1 && c.P.Count == 0)
					held = Flat && std::fabs(r.Vz - Prim.P.Velocity.z) <= BAND && IsHold(Ctx, r);
				else
					held = std::fabs(r.Aux - Prim.P.Remainder) <= 1e-5f && IsHold(Ctx, r);

				bool skip = false;
				if (Count >= 1)
					skip = Best.Bad != s.Bad ? s.Bad : (Bucket(Best.Value) == 8 ? !(Best.Speed < s.Speed) : !(Best.Value < 1.0));

				if (skip)
				{
					s.Value = SKIPPED;
					++Count;
					++Skipped;
				}
				else
				{
					if (lazy && !held && Evals > 3)
					{
						Queue.push_back({ c.P, r, s, c.Head });
						++Count;
						return false;
					}
					if (!held)
						Lookahead(c.P, r, c.Head, s);
					if (++Count == 1)
					{
						Take(c, s);
						return Perfect();
					}
				}

				if (Better(s, Best))
					Take(c, s);
				return Perfect();
			}

			void RunQueue()
			{
				if (Queue.empty() || Perfect())
					return;
				std::sort(Queue.begin(), Queue.end(), [](const Entry& a, const Entry& b) { return Better(a.S, b.S); });
				for (Entry& e : Queue)
				{
					if (!Better(e.S, Best))
						break;
					Lookahead(e.P, e.R, e.Head, e.S);
					if (Better(e.S, Best))
					{
						Cand c;
						c.P = e.P;
						c.R = e.R;
						c.Head = e.Head;
						Take(c, e.S);
					}
					if (Perfect() || LookBudget < 1)
						break;
				}
			}
		};

		bool SolveLeg(const World& w, const Body& prim, const Body* sec, const Switches& sw, Result& out, Sit* outSit, bool probe)
		{
			Sit ctx = MakeSit(&prim, sec);
			if (!(sw.Leg || sw.Head) || !Acquire(w, ctx))
			{
				out.Why = "no wall";
				return false;
			}
			if (!probe)
			{
				LastLine.Wall = true;
				LastLine.Mesh = ctx.MeshPlane;
				LastLine.HasLeg = ctx.HasLeg;
				LastLine.Legs = ctx.LegCount;
				LastLine.LegDz = prim.P.Origin.z - ctx.LegZ;
			}

			bool go = Flags(ctx, sw.Leg, sw.Head);
			if (!ctx.LegFlag && !ctx.HeadFlag)
			{
				if (outSit)
					*outSit = ctx;
				out.Why = sw.Leg ? "no leg line" : "no head line";
				return false;
			}
			if (outSit)
				*outSit = ctx;

			if (probe)
			{
				if (!go)
				{
					out.Why = "gap too wide";
					return false;
				}
				// unsure: the probe picks the line list by the twin's duck, purpose not decoded
				go = prim.P.Ducked ? ctx.HasLeg : ctx.HasHead;
			}
			if (!go)
			{
				out.Why = probe ? "probe: no line" : "gap too wide";
				return false;
			}

			Search s(w, prim, ctx);
			s.RefSpeed = ctx.SlideOk ? ctx.VAlong : ctx.Speed2D;
			s.UlpTol = 64.0 * ctx.HalfUlpN;
			s.Lk.Leg = sw.Leg;
			s.Lk.Head = sw.Head;
			s.Lk.VRef = ctx.VAlong;
			if (ctx.HeadFlag)
				for (int i = 0; i < ctx.HeadCount; ++i)
					s.Flat = s.Flat && ctx.Head[i].ZLo == ctx.Head[i].ZHi;
			if (ctx.LegFlag)
				for (int i = 0; i < ctx.LegCount; ++i)
					s.Flat = s.Flat && ctx.Leg[i].ZLo == ctx.Leg[i].ZHi;
			LastSolve.RefSpeed = s.RefSpeed;

			const Plan* seed = Seed.Valid && Seed.Tick + 1 == ctx.Tick ? &Seed.P : nullptr;
			Candidates(w, ctx, seed, [&](const Cand& c) { return s.Evaluate(c, true); }, s.B, false);
			const int searchUsed = s.B.Used[0] + s.B.Used[1];
			const auto stats = [&]()
				{
					LastSolve.Cands = s.Count;
					LastSolve.Evals = s.Evals;
					LastSolve.Queued = static_cast<int>(s.Queue.size());
					LastSolve.Skipped = s.Skipped;
					LastSolve.Score = s.Best.Value;
					LastSolve.Speed = s.Best.Speed;
					out.Work += s.Work + searchUsed;
				};
			if (s.Count == 0)
			{
				stats();
				out.Why = "no candidate";
				return false;
			}

			s.RunQueue();

			if (s.Best.Bad)
			{
				if (s.Best.Value < -4.0)
				{
					stats();
					out.Why = "dead ahead";
					return false;
				}
				Plan hold = Coast();
				Cand io;
				if (Commit(w, ctx, io))
					hold = io.P;
				++s.Work;
				const Body held = Run(w, ctx, hold);
				int budget = SEARCH_BUDGET;
				Body at;
				const int t = TicksUntilCatch(w, held, sw.Leg, sw.Head, s.Work, budget, at);
				LastSolve.CatchIn = t;
				const float keep = (std::max)(s.Best.Speed, 0.f) * 32.f;
				const float wait = t < NEVER ? hypotf(at.P.Velocity.x, at.P.Velocity.y) * static_cast<float>(32 - t) : 0.f;
				if (wait > keep)
				{
					stats();
					out.Why = "waiting catches faster";
					return false;
				}
			}

#ifdef LEG_SURF_HAS_ACCEL_ASSIST
			if (sw.Accel)
			{
				Plan slots[16];
				const int n = AccelVariants(w, ctx, s.BestRec, slots);
				for (int i = 0; i < n; ++i)
				{
					if (s.BestRec.P.Count > 0 && (Bucket(s.Best.Value) == 8 || s.Best.Value >= 1.0))
						break;
					Cand v = s.BestRec;
					v.P = slots[i];
					++s.Work;
					Run(w, ctx, v.P, &v.R);
					s.Evaluate(v, false);
				}
			}
#endif

			bool positive = s.Best.Value > 0.0;
			if (probe && s.Best.Inconclusive && !positive)
			{
				++s.Work;
				const Body after = Run(w, ctx, s.BestRec.P);
				int budget = SEARCH_BUDGET;
				bool indirect = false, inconclusive = false;
				positive = Future(w, after, &s.BestRec.P, s.BestRec.Head, s.Lk, s.Work, budget, indirect, inconclusive, [](double) { return true; }) > 0.0;
			}
			stats();
			if (probe && !positive)
			{
				out.Why = "probe: no catch ahead";
				return false;
			}

			const int work = out.Work;
			out = Result{};
			out.Type = Kind::Surf;
			out.P = s.BestRec.P;
			out.Pred = s.BestRec.R;
			out.Head = s.BestRec.Head;
			out.Duck = prim.P.Ducked;
			out.LineValid = true;
			out.Nx = ctx.Nx;
			out.Ny = ctx.Ny;
			out.Gap = ctx.Gap;
			out.Work = work;
			out.Why = s.Best.Bad ? "lossy" : (s.Best.Value >= 1.0 - s.UlpTol ? (s.Best.Indirect ? "hold via catch" : "hold") : (s.Best.Value > 0.0 ? "catch ahead" : "no catch ahead"));

			Seed.Valid = true;
			Seed.Tick = ctx.Tick;
			Seed.P = Header(s.BestRec.P);
			return true;
		}
	}

	bool Solve(const World& w, const Body& prim, const Body* sec, const Switches& sw, Result& out, Sit* outSit, bool probe)
	{
		LastSolve = SolveStats{};
		const bool ok = SolveLeg(w, prim, sec, sw, out, outSit, probe);
		if (!ok)
			Seed.Valid = false;
		return ok;
	}

	bool GateKeep(const World& w, const Result& r, const Sit& so, const Switches& sw, int& work)
	{
		if (r.Type == Kind::None || !so.S)
			return false;
		++work;
		const Body end = Run(w, so, r.P);
		int budget = SEARCH_BUDGET;
		return TrySurf(w, end, sw.Leg, sw.Head, work, budget);
	}

	bool AirStuck(const World& w, const Body& prim, const Body* sec, Result& out, double untilMs)
	{
		AirStuckStats& st = LastAirStuck;
		st = AirStuckStats{};
		const Body& live = sec ? *sec : prim;
		const float s0 = hypotf(live.P.Velocity.x, live.P.Velocity.y);
		const float z0 = prim.P.Origin.z;
		st.Speed0 = s0;
		const auto fail = [&](const char* why)
			{
				out.Why = st.Why = why;
				return false;
			};
		// deviation: a clock cap on top of the unit budgets; the search gets 85 % of it so the verify is not starved (lab: 60 % lost hangs)
		const double now = AirModel::Clock();
		const double searchUntil = untilMs > 0.0 ? now + 0.85 * (untilMs - now) : 0.0;
		const auto lateBy = [&](double until)
			{
				const bool l = until > 0.0 && AirModel::Clock() >= until;
				st.OutOfTime = st.OutOfTime || l;
				return l;
			};
		const auto late = [&]() { return lateBy(searchUntil); };

		Sit p = MakeSit(&prim, sec);
		++out.Work;
		if (!Acquire(w, p))
			return fail("as: no wall");

		// deviation: the lip tick's stop dead sees half the accel, so a hang there brakes < ~23 u/s only (live arrivals 30-70).
		// Falling beside a wall whose top is under the feet: brake flat speed to 0 now, the player's own push keeps it flush, HangFamily
		// hangs it at the lip. Lab 12-09 vs before: air 9.7 -> 33.9 %, airslow 34.3 -> 61.9, airend 4 -> 39, airjump 54.2 -> 87.9, airhead 46.1 -> 48.0
		const auto preBrake = [&](const char* why) -> bool
			{
				if (p.Rising)
					return fail(why);
				if (!p.Hit || !(p.Gap < MESH_GATE))
					return fail("as: gap / no line, brake: not flush");
				if (p.Speed2D < 1.f)
					return fail("as: gap / no line, brake: already slow");
				constexpr float LIP_RANGE = 64.f;
				const float feet = live.P.Origin.z, h = live.P.Ducked ? 54.f : 72.f;
				CGameTrace tr{};
				const char* lipWhy = "as: gap / no line, brake: wall above the feet";
				// wall above the lip set back under 1/32 (live 12-09 flush at the apex): the 1/32 shift starts solid, retry at 1/256
				for (const float k : { p.Gap + 0.03125f, p.Gap + 0.00390625f })
				{
					const Vector3D from(live.P.Origin.x - k * p.Nx, live.P.Origin.y - k * p.Ny, feet);
					tr = CGameTrace{};
					if (!TraceHull(w, from, Vector3D(from.x, from.y, feet - LIP_RANGE), Vector3D(-16.f, -16.f, 0.f), Vector3D(16.f, 16.f, h), tr))
					{
						lipWhy = "as: gap / no line, brake: trace refused";
						break;
					}
					if (TrickCore::StartSolid(tr))
						continue;
					lipWhy = !(tr.Fraction < 1.f) ? "as: gap / no line, brake: no top within 64" : tr.Normal.z < 0.7f ? "as: gap / no line, brake: top too steep" : nullptr;
					break;
				}
				if (lipWhy)
					return fail(lipWhy);
				const float lipZ = feet - tr.Fraction * LIP_RANGE;

				// flat speed to 0: a k/64 press against it (whole tick past AccelTick), the slowest end wins. Owning the slow ticks after
				// (a coast or a small into-wall target) lost the hang in the lab (airjump 87.9 -> 4.2 %)
				const double da = -p.VAlong, di = -p.VInto;
				const double need = std::hypot(da, di);
				const float yaw = Norm180(static_cast<float>(std::atan2(di, da) * 57.29577951308232 * static_cast<double>(p.Side) + static_cast<double>(p.SlideYaw)));
				Plan best;
				TickRec bestRec;
				float bestErr = FLT_MAX;
				const auto tryPlan = [&](const Plan& q)
					{
						TickRec rec;
						Run(w, p, q, &rec);
						++out.Work;
						if (!rec.Ok || rec.Ended)
							return;
						const float err = hypotf(rec.Vx, rec.Vy);
						if (err < bestErr)
						{
							bestErr = err;
							best = q;
							bestRec = rec;
						}
					};
				const int k0 = p.AccelTick > 0.f ? static_cast<int>(std::lround(need / (p.AccelTick / 64.0))) : 0;
				if (k0 >= 64)
				{
					Plan q;
					q.Fwd0 = true;
					q.Yaw0 = q.Yaw1 = yaw;
					tryPlan(q);
				}
				else
					for (const int n : { k0 - 1, k0, k0 + 1 })
						if (1 <= n && n <= 63)
						{
							Plan q;
							q.Type = 2;
							q.N = n;
							q.Fwd0 = true;
							q.Fwd1 = false;
							q.Yaw0 = q.Yaw1 = yaw;
							tryPlan(q);
						}
				if (bestErr == FLT_MAX)
					return fail("as: gap / no line, brake: no plan stays in the air");

				const int work = out.Work;
				out = Result{};
				out.Type = Kind::AirStuck;
				out.P = best;
				out.Pred = bestRec;
				out.Duck = prim.P.Ducked;
				out.LineValid = true;
				out.Nx = p.Nx;
				out.Ny = p.Ny;
				out.Gap = p.Gap;
				out.Parked = false;
				out.Work = work;
				out.Why = st.Why = "as: brake to the lip";
				st.HasLeg = true;
				st.FeetZ = feet;
				st.LegZ = lipZ;
				st.Gap = p.Gap;
				Seed.Valid = false;
				AsPrev = false;
				return true;
			};
		bool go;
		if (p.Rising)
		{
			p.LegFlag = p.HasLeg;
			p.HeadFlag = p.HasHead;
			go = (p.HasLeg || p.HasHead) && p.MeshPlane && p.Gap < MESH_GATE;
		}
		else
			go = Flags(p, true, true);
		st.Rising = p.Rising;
		st.Leg = p.LegFlag;
		st.Head = p.HeadFlag;
		st.Gap = p.Gap;
		st.HasLeg = p.HasLeg;
		st.HasHead = p.HasHead;
		st.FeetZ = prim.P.Origin.z;
		st.LegZ = p.LegZ;
		st.HeadZ = p.HeadZ;
		if (!go)
			return preBrake("as: gap / no line");

		const Plan* prev = AsPrev && Seed.Valid && Seed.Tick + 1 == p.Tick ? &Seed.P : nullptr;
		st.Prev = prev != nullptr;
		Kept kept[4];
		int n = 0, pick = -1, budget = SEARCH_BUDGET;
		{
			AsOn on;
			Budget b;
			// sink b62d0: the 4 slowest by whole u/s, higher end z first on a tie; stop on a hang or a full brake
			Candidates(w, p, prev, [&](const Cand& c) -> bool
				{
					++st.Cands;
					if (c.R.Vz > RISE_VZ)
						return late();
					const float s = hypotf(c.R.Vx, c.R.Vy);
					if (s > s0 - 3.f && !(p.VMax > s0))
						return late();
					int pos = n;
					while (pos > 0)
					{
						const Kept& o = kept[pos - 1];
						if (!(floorf(s) == floorf(o.Key) ? c.R.Origin.z > o.C.R.Origin.z : o.Key > s))
							break;
						--pos;
					}
					if (pos <= 3)
					{
						for (int k = (std::min)(n, 3); k > pos; --k)
							kept[k] = kept[k - 1];
						kept[pos].C = c;
						kept[pos].Key = s;
						n = (std::min)(n, 3) + 1;
					}
					if (s < 1.f && c.R.Origin.z >= z0)
						return true;
					if (s <= fmaf(p.AccelTick, -0.9f, s0))
						return true;
					if (s <= s0 && p.VMax > s0 && c.R.Origin.z >= z0)
						return true;
					return late();
				}, b, false);
			out.Work += b.Used[0] + b.Used[1];

			// srch L791-826: the first whose next tick still catches (own plan as prev), shared budget
			for (int i = 0; i < n && pick < 0 && budget > 0; ++i)
			{
				if (i > 0 && lateBy(untilMs))
					break;
				const Body end = Run(w, p, kept[i].C.P);
				++out.Work;
				++st.Tried;
				if (TrySurf(w, end, true, true, out.Work, budget, &kept[i].C.P))
					pick = i;
			}
		}
		st.Kept = n;
		st.Pick = pick;
		st.BudgetLeft = budget;
		if (pick < 0)
			return fail(n ? "as: none verified" : "as: no candidate");

		const Cand& c = kept[pick].C;
		const int work = out.Work;
		out = Result{};
		out.Type = Kind::AirStuck;
		out.P = c.P;
		out.Pred = c.R;
		out.Head = HeadOrLeg(p, c.R);
		out.Duck = prim.P.Ducked;
		out.LineValid = p.Hit;
		out.Nx = p.Nx;
		out.Ny = p.Ny;
		out.Gap = p.Gap;
		out.Parked = true;
		out.Work = work;
		out.Why = st.Why = "air stuck";
		st.PickSpeed = kept[pick].Key;

		Seed.Valid = true;
		Seed.Tick = p.Tick;
		Seed.P = Header(c.P);
		AsPrev = true;
		return true;
	}

	void AirStuckPrevOff()
	{
		AsPrev = false;
	}

	void DropSeed()
	{
		Seed.Valid = false;
		AsPrev = false;
	}
}
