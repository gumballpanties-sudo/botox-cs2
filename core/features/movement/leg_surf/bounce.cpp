#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <vector>

namespace LegSurf
{
	namespace
	{
		constexpr float DEG2RAD = 0.0174532924f;
		constexpr float GATE_GAP = 0.25f;
		constexpr int LOOK_CAP = 512;
		// a look-ahead test: the approach holds wall gap HOVERS[Hover] up to the tick before a line's crossing; that tick ends at Gap with Into u/s
		// toward the wall (0, 0 = the approach as it is). The sweep must meet the wall as the line passes the feet / head, so a line early in
		// the crossing tick needs speed at its start. Gaps under 7/256 end in a hit, the game pushes the hull back out to 1/16
		constexpr double HOVERS[] = { 0.02734375, 0.033, 0.045, 0.0625, 0.08, 0.10, 0.13, 0.17, 0.22 };
		constexpr int HOVER_COUNT = static_cast<int>(sizeof(HOVERS) / sizeof(HOVERS[0]));
		struct Job
		{
			int Hover;
			double Gap, Into;
		};
		// best cover first (lab 12-15, 3927 crossings with a bounce: the first 2738, the first 9 3590, all 3766)
		constexpr Job JOBS[] = { { 0, 0.0, 0.0 }, { 3, 0.031, 3.0 }, { 5, 0.02734375, 0.0 }, { 6, 0.02734375, 9.0 }, { 2, 0.02734375, 0.0 }, { 7, 0.0625, 6.0 }, { 4, 0.02734375, 16.0 },
			{ 4, 0.031, 3.0 }, { 8, 0.0, 0.0 }, { 5, 0.051, 20.0 }, { 8, 0.15, 30.0 }, { 5, 0.078, 12.0 }, { 4, 0.031, 25.0 }, { 4, 0.02734375, 0.0 }, { 8, 0.031, 3.0 }, { 0, 0.15, 30.0 },
			{ 1, 0.02734375, 0.0 }, { 6, 0.02734375, 16.0 }, { 6, 0.02734375, 0.0 } };
		constexpr int JOB_COUNT = static_cast<int>(sizeof(JOBS) / sizeof(JOBS[0]));
		constexpr int AIM_BUDGET = 250;
		constexpr double AIM_MS = 3.0;       // a cmd
		constexpr double AIM_RISE_MS = 30.0; // a rise: a flat wall full of triangle seams never pays

		struct Entry
		{
			Plan P;
			TickRec R;
			bool Head = false;
			float Speed = 0.f;
		};

		struct Ctx
		{
			const World& W;
			const Switches& Sw;
			const Body& Live;
			const Sit& P;
			bool Transition = false;
			bool AcqRise = false;
			Result& R;
			Result Rcopy;
			int Status = -1;
			int Cands = 0, Off = 0, Slow = 0, Pool = 0, Tries = 0, Near = 0, NearTries = 0, NearKept = 0;
		};

		// one line per rise beside a wall: where the bounce was lost (no line, gap gate, no candidate, game refused)
		struct Rise
		{
			int Last = 0, Cmds = 0, Wall = 0, Lines = 0, Wide = 0, Windows = 0, Cands = 0, Off = 0, Slow = 0, Pool = 0, Tries = 0, Near = 0, NearTries = 0, NearKept = 0, WinAt = -1, KeptAt = -1;
			int PoseWindows = 0, PoseCands = 0, PoseKept = 0, PoseLater = 0;
			int Aimed = 0, AimTests = 0;
			double AimGap = 0.0, AimEnd = 0.0, AimInto = 0.0, AimMs = 0.0;
			float Vz0 = 0.f, Gap0 = NAN, MinGap = FLT_MAX, WinGap = NAN, WinVz = 0.f;
			bool WinDucked = false;
		} rise;

		// what this rise's approach is steered to: tested a few a cmd, kept until its crossing tick is over
		struct Aim
		{
			int Last = 0, Cross = 0, Done = 0;   // live tick, the crossing worked on, crossings up to here have nothing
			int Job = 0;
			bool Good = false, Ducked = false, Leg = false, Head = false;
			float Nx = 0.f, Ny = 0.f;
			double Ms = 0.0;
		} aim;

		// the walk up to the crossing (the tick before it, the crossing tick)
		struct Walk
		{
			bool On = false, Dry = false;   // Dry: walked to the top, no (further) line
			int Live = 0;
			Body Before, At;
		} walks[HOVER_COUNT];
		int lineAhead = 0;   // the furthest crossing tick a walk of this rise met

		void RiseFlush()
		{
			if (rise.Cmds && rise.Wall)
				MESSAGE_INFO("[bounce] rise over: %d cmds from vz %.1f, gap first %.4f min %.4f, wall %d, line %d (gap over gate %d), searched %d (first at cmd %d, vz %.1f, gap %.4f, ducked %d): cands %d, switched off %d, slower %d, pool %d, game tries %d, near misses %d (game tries %d, kept %d), duck pose searched %d (cands %d, kept %d, waited for a later bounce %d), aimed %d (hover %.4f then gap %.4f at %.0f u/s in, %d tests, %.1f ms), kept %s",
					rise.Cmds, rise.Vz0, rise.Gap0, rise.MinGap == FLT_MAX ? NAN : rise.MinGap, rise.Wall, rise.Lines, rise.Wide, rise.Windows, rise.WinAt, rise.WinVz, rise.WinGap,
					rise.WinDucked ? 1 : 0, rise.Cands, rise.Off, rise.Slow, rise.Pool, rise.Tries, rise.Near, rise.NearTries, rise.NearKept, rise.PoseWindows, rise.PoseCands, rise.PoseKept,
					rise.PoseLater, rise.Aimed, rise.AimGap, rise.AimEnd, rise.AimInto, rise.AimTests, rise.AimMs, rise.KeptAt >= 0 ? "yes" : "no");
			rise = Rise{};
		}

		Plan Coast()
		{
			Plan p;
			p.Yaw0 = p.Yaw1 = FLT_MIN;
			return p;
		}

		Sit MakeSit(const Body* prim, const Body* sec, int tick)
		{
			Sit s;
			s.S = prim;
			s.Base = sec;
			s.Tick = tick;
			return s;
		}

		// the same user cmd rides every simulated tick
		Body Next(const Body& end, const Body& live, int tick)
		{
			Body b = end;
			b.Held = live.Held;
			b.FwdNow = live.FwdNow;
			b.LeftNow = live.LeftNow;
			b.ViewYaw = live.ViewYaw;
			b.Tick = tick;
			return b;
		}

		TickRec Run(const World& w, const Sit& s, Plan p, Body* end)
		{
			const Body& start = *s.S;
			p.Duck = (start.Held & IN_DUCK) != 0 || s.S->P.Ducked;
			return SimPlan(w, start, p, end);
		}

		float Along(const Sit& s, float vx, float vy)
		{
			return s.SlideOk ? cosf(DEG2RAD * s.SlideYaw) * vx + sinf(DEG2RAD * s.SlideYaw) * vy : hypotf(vx, vy);
		}

		void Take(Result& out, const Result& src)
		{
			const int work = out.Work;
			out = src;
			out.Work = work;
		}

		bool Same(const TickRec& a, const TickRec& b)
		{
			return a.Origin.x == b.Origin.x && a.Origin.y == b.Origin.y && a.Origin.z == b.Origin.z && a.Vx == b.Vx && a.Vy == b.Vy && a.Vz == b.Vz && a.Aux == b.Aux;
		}

		bool CommitLazy(Ctx& c)
		{
			if (c.Status < 0)
			{
				c.Status = 0;
				Cand io;
				if (c.AcqRise && !c.Transition && c.P.MeshPlane && c.P.SlideOk && Commit(c.W, c.P, io))
				{
					c.Rcopy.Type = Kind::Approach;
					c.Rcopy.P = io.P;
					c.Rcopy.Pred = io.R;
					c.Rcopy.Why = "approach";
					c.Status = 1;
				}
			}
			return c.Status > 0;
		}

		// speed after 4 more no-input ticks; `post` = body after the tested tick
		float CoastSpeed(Ctx& c, const Sit& p, Body post, TickRec& tr)
		{
			for (int i = 1; i != 5; i++)
			{
				if (tr.Ended)
					break;
				const Body b = Next(post, c.Live, p.Tick + i);
				const TickRec o = Run(c.W, MakeSit(&b, nullptr, p.Tick + i), Coast(), &post);
				c.R.Work++;
				if (!o.Ok)
					return FLT_MAX;
				if (o.Ended)
					break;
				tr = o;
			}
			return Along(p, tr.Vx, tr.Vy);
		}

		// "what if no bounce": first tick = approach plan (or coast) from the live pose
		float NoBounceFirst(Ctx& c, const Sit& p)
		{
			const Plan ap = CommitLazy(c) ? c.Rcopy.P : Coast();
			Body end;
			TickRec at = Run(c.W, c.P, ap, &end);
			c.R.Work++;
			return CoastSpeed(c, p, end, at);
		}

		float NoBounceNext(Ctx& c, const Sit& p2)
		{
			Plan ap = Coast();
			Cand io;
			if (p2.MeshPlane && p2.SlideOk && Commit(c.W, p2, io))
				ap = io.P;
			Body end;
			TickRec o = Run(c.W, p2, ap, &end);
			c.R.Work++;
			return CoastSpeed(c, p2, end, o);
		}

		constexpr int ROBUST_POOL = 16;
		constexpr int NUDGES = 6;

		// nudged re-traces of the tick's first contact sweep that hit the same plane (game floats differ at the ulp / 1/64 level)
		int Robust(const World& w, const AirModel::BumpLog& d)
		{
			int k = 0;
			while (k < d.Count && d.B[k].Fraction >= 1.f)
				++k;
			if (k == d.Count)
				return NUDGES;
			const AirModel::Bump& b = d.B[k];
			const Vector3D maxs(w.Rules.Maxs.x, w.Rules.Maxs.y, b.Ducked ? 54.f : 72.f);
			static constexpr float dz[NUDGES] = { 1.f / 256.f, -1.f / 256.f, 1.f / 64.f, -1.f / 64.f, 0.f, 0.f };
			static constexpr float ulp[NUDGES] = { 0.f, 0.f, 0.f, 0.f, 1.f, -1.f };
			int score = 0;
			for (int i = 0; i < NUDGES; i++)
			{
				Vector3D from = b.From, to = b.To;
				from.z += dz[i];
				to.z += dz[i];
				if (ulp[i] != 0.f)
				{
					from.x = std::nextafter(from.x, ulp[i] * FLT_MAX);
					from.y = std::nextafter(from.y, ulp[i] * FLT_MAX);
				}
				CGameTrace t{};
				if (!TraceHull(w, from, to, w.Rules.Mins, maxs, t) || TrickCore::StartSolid(t) || !(t.Fraction < 1.f))
					continue;
				const float dot = t.Normal.x * b.Normal.x + t.Normal.y * b.Normal.y + t.Normal.z * b.Normal.z;
				score += fabsf(t.Fraction - b.Fraction) < 0.02f && dot > 0.95f;
			}
			return score;
		}

		// first: stops on the first bounce that keeps its speed, `out` untouched
		bool Search(Ctx& c, const Sit& p, int budget, bool next, Result& out, bool first = false)
		{
			bool any = false;
			const float cs = cosf(DEG2RAD * p.SlideYaw), sn = sinf(DEG2RAD * p.SlideYaw);
			const float ref = p.SlideOk ? p.VAlong : p.Speed2D;
			std::vector<Entry> v;
			std::vector<Cand> nearMiss;
			const bool check = !next && BounceGameCheck;
			RiseNearMisses = check ? &nearMiss : nullptr;
			Budget b;
			b.Limit[0] = budget;
			b.Limit[1] = budget + budget / 2;
			Candidates(c.W, p, nullptr, [&](const Cand& k)
			{
				c.Cands += !next;
				const bool head = HeadOrLeg(p, k.R);
				if (head ? !c.Sw.HeadBounce : !c.Sw.Bounce)
				{
					c.Off += !next;
					return false;
				}
				const float spd = p.SlideOk ? k.R.Vx * cs + k.R.Vy * sn : hypotf(k.R.Vx, k.R.Vy);
				if (ref + -3.f > spd)
				{
					c.Slow += !next;
					return false;
				}
				if (first)
				{
					Body post;
					TickRec tr = k.R;
					Run(c.W, p, k.P, &post);
					c.R.Work++;
					any = !(0.5f * ref > CoastSpeed(c, p, post, tr)) || !(ref >= 10.f);
					return any;
				}
				v.push_back({ k.P, k.R, head, spd });
				return false;
			}, b, false);
			RiseNearMisses = nullptr;
			if (first)
				return any;
			std::stable_sort(v.begin(), v.end(), [](const Entry& a, const Entry& e) { return a.Speed > e.Speed; });

			std::vector<TickRec> tried;
			bool altDone = false;
			float altSpd = 0.f;

			// game-checked: the game's float path flips fragile contacts, so robust catches get the trials first
			struct Pooled
			{
				const Entry* E;
				Body Post;
				int Score;
			};
			std::vector<Pooled> pool;
			if (check)
			{
				for (const Entry& e : v)
				{
					if (static_cast<int>(pool.size()) >= ROBUST_POOL)
						break;
					if (std::any_of(pool.begin(), pool.end(), [&](const Pooled& q) { return Same(q.E->R, e.R); }))
						continue;
					AirModel::BumpLog dbg;
					AirModel::Debug = &dbg;
					Body post;
					Run(c.W, p, e.P, &post);
					AirModel::Debug = nullptr;
					c.R.Work++;
					pool.push_back({ &e, post, Robust(c.W, dbg) });
				}
				std::stable_sort(pool.begin(), pool.end(), [](const Pooled& a, const Pooled& b) { return a.Score > b.Score; });
			}

			int tries = 0, keptScore = -1;
			bool found = false, spent = false;
			const size_t count = check ? pool.size() : v.size();
			for (size_t i = 0; i < count; i++)
			{
				const Entry& e = check ? *pool[i].E : v[i];
				if (std::any_of(tried.begin(), tried.end(), [&](const TickRec& t) { return Same(t, e.R); }))
					continue;
				Body post;
				if (check)
					post = pool[i].Post;
				else
				{
					Run(c.W, p, e.P, &post);
					c.R.Work++;
				}
				TickRec tr = e.R;
				const float spd = CoastSpeed(c, p, post, tr);
				const bool ok = !(0.5f * ref > spd) || !(ref >= 10.f);
				if (!ok && !altDone)
				{
					altSpd = next ? NoBounceNext(c, p) : NoBounceFirst(c, p);
					altDone = true;
				}
				if (ok || (altDone && 0.5f * ref > altSpd))
				{
					out = Result{};
					out.Type = Kind::Bounce;
					out.P = e.P;
					out.Pred = e.R;
					out.Head = e.Head;
					out.Duck = p.S->P.Ducked;
					out.LineValid = true;
					out.Nx = p.Nx;
					out.Ny = p.Ny;
					out.Gap = p.Gap;
					out.Why = next ? "bounce next" : "bounce";
					// the clone's edge clip is not always the game's: the next candidate when the game rises past it
					// out of trials = unchecked; the keep check would drop it and the approach with it
					const int game = check ? BounceGameCheck(out) : 1;
					tries += check;
					found = game > 0;
					if (found && check)
						keptScore = pool[i].Score;
					spent = game < 0;
					if (game != 0)
						break;
					tried.push_back(e.R);
					continue;
				}
				tried.push_back(e.R);
			}
			// the model's edge contact is not always the game's: plans it saw touch without a bounce, the game judges them
			int nearTries = 0;
			if (check && !found && !spent && !nearMiss.empty())
			{
				std::stable_sort(nearMiss.begin(), nearMiss.end(), [](const Cand& a, const Cand& e) { return a.R.Vz < e.R.Vz; });
				for (const Cand& k : nearMiss)
				{
					if (std::any_of(tried.begin(), tried.end(), [&](const TickRec& t) { return Same(t, k.R); }))
						continue;
					tried.push_back(k.R);
					Result r = Result{};
					r.Type = Kind::Bounce;
					r.P = k.P;
					r.Pred = k.R;
					r.Head = HeadOrLeg(p, k.R);
					r.Duck = p.S->P.Ducked;
					r.LineValid = true;
					r.Nx = p.Nx;
					r.Ny = p.Ny;
					r.Gap = p.Gap;
					r.Why = "bounce, game judged";
					if (r.Head ? !c.Sw.HeadBounce : !c.Sw.Bounce)
						continue;
					const int game = BounceGameCheck(r);
					if (game < 0)
						break;
					++nearTries;
					if (game == 0)
						continue;
					const float spd = p.SlideOk ? r.Pred.Vx * cs + r.Pred.Vy * sn : hypotf(r.Pred.Vx, r.Pred.Vy);
					if (ref + -3.f > spd)
						continue;
					out = r;
					found = true;
					break;
				}
			}
			if (!next)
			{
				c.Pool = static_cast<int>(count);
				c.Tries = tries;
				c.Near = static_cast<int>(nearMiss.size());
				c.NearTries = nearTries;
				c.NearKept = found && nearTries > 0;
			}
			if (check && !pool.empty())
			{
				static ULONGLONG last = 0;
				if (MovementInternal::LogEvery(last, 300))
				{
					char scores[96] = {};
					int n = 0;
					for (size_t i = 0; i < pool.size() && n >= 0 && n < static_cast<int>(sizeof(scores)) - 4; i++)
						n += snprintf(scores + n, sizeof(scores) - n, "%d ", pool[i].Score);
					MESSAGE_INFO("[bounce] robust order: pool %d scores %s(of %d nudges), %d game tries, kept %s score %d", static_cast<int>(pool.size()), scores, NUDGES, tries,
						found ? "yes" : "no", keptScore);
				}
			}
			return found;
		}

		void Log(const char* what, const Result& r, float a, float b)
		{
			static ULONGLONG last = 0;
			if (MovementInternal::LogEvery(last, 300))
				MESSAGE_INFO("[bounce] %s type=%d%s vz=%.2f a=%.2f b=%.2f work=%d", what, (int)r.Type, r.Head ? " head" : " leg", r.Pred.Vz, a, b, r.Work);
		}

		// a4b00: the Use Duck Pose alternative of this tick. No duck change (standing, duck not held): a forced duck, leg lines only.
		// Duck change: the live body keeping the duck the user lets go of, head lines too
		bool DuckPoseGate(const World& w, const Body& live, bool transition, const Switches& sw, bool dpAlt, Body& twin, Sit& out, int& work)
		{
			if (!dpAlt)
				return false;
			const Body* prim = &live;
			const Body* sec = nullptr;
			if (!transition)
			{
				if (!DuckTwin(w, live, twin))
					return false;
				prim = &twin;
				sec = &live;
			}
			out = MakeSit(prim, sec, live.Tick);
			work += transition ? 1 : 2;
			if (!Acquire(w, out) || !out.Rising)
				return false;
			out.LegFlag = sw.Bounce && out.HasLeg;
			out.HeadFlag = transition && sw.HeadBounce && out.HasHead;
			return (out.LegFlag || out.HeadFlag) && GATE_GAP > out.Gap;
		}
	}

	int (*BounceGameCheck)(Result& r) = nullptr;

	namespace
	{
		bool InReach(Ctx& c, Sit& s, const Body& b)
		{
			s = MakeSit(&b, nullptr, b.Tick);
			c.R.Work += 2;
			const bool ok = Acquire(c.W, s);
			s.LegFlag = ok && s.Rising && c.Sw.Bounce && s.HasLeg;
			s.HeadFlag = ok && s.Rising && c.Sw.HeadBounce && s.HasHead;
			return ok;
		}

		// the approach at one gap up to the next crossing tick after aim.Done. The live approach is hover 0: its walk stays good
		bool WalkOn(Ctx& c, const Body& prim, const Sit& P, int hover)
		{
			Walk& walk = walks[hover];
			const bool fresh = walk.On && (hover == 0 || walk.Live == prim.Tick) && walk.Before.Tick >= prim.Tick;
			if (walk.Dry)
				return false;
			if (fresh && walk.At.Tick > aim.Done)
				return true;
			walk.On = false;
			RiseGap = HOVERS[hover];
			Body body = fresh ? walk.At : prim;
			Sit at = P;
			at.S = &body;
			bool ok = fresh ? InReach(c, at, body) : true;
			for (int i = 1; i < LOOK_CAP && !PastSearchTime(); i++)
			{
				Cand io;
				Body end;
				walk.Before = body;
				const TickRec t = Run(c.W, at, ok && at.MeshPlane && at.SlideOk && Commit(c.W, at, io) ? io.P : Coast(), &end);
				c.R.Work++;
				if (!t.Ok || t.Ended)
					break;
				body = Next(end, c.Live, body.Tick + 1);
				ok = InReach(c, at, body);
				if (!at.Rising)
					break;
				if (!(at.LegFlag || at.HeadFlag) || body.Tick <= aim.Done)
					continue;
				walk.On = true;
				walk.Live = prim.Tick;
				walk.At = body;
				lineAhead = (std::max)(lineAhead, body.Tick);
				break;
			}
			walk.Dry = !walk.On && !PastSearchTime();
			return walk.On;
		}

		// can the hull meet the wall as a line passes: the press left over between coast and full press, 0.5 = the middle (lab 12-15: the hits)
		bool Meets(const World& w, const Sit& cross, float gap, float into)
		{
			const float g = w.Rules.Gravity;
			if (!(g > 0.f))
				return true;
			const float vz = cross.S->P.Velocity.z, h = cross.S->P.Ducked ? 54.f : 72.f, z = cross.S->P.Origin.z;
			const auto meets = [&](const Line& l, float from)
				{
					for (const float lz : { l.ZLo, l.ZHi })
					{
						const float dz = lz - from, q = vz * vz - 2.f * g * dz;
						const float t = dz <= 0.f ? 0.f : q < 0.f ? 1.f : (std::min)(1.f, (vz - sqrtf(q)) * 64.f / g);
						const float push = (std::min)(cross.VMax - into, 0.5f * cross.AccelTick * t) * t / 64.f, left = gap - into * t / 64.f;
						if (-push - 0.004f <= left && left <= 1.5f * push + 0.004f)
							return true;
					}
					return false;
				};
			for (int i = 0; cross.LegFlag && i < cross.LegCount; i++)
				if (meets(cross.Leg[i], z))
					return true;
			for (int i = 0; cross.HeadFlag && i < cross.HeadCount; i++)
				if (meets(cross.Head[i], z + h))
					return true;
			return false;
		}

		// the job's tick from the one before the crossing: has the crossing tick a bounce then. t / plan = that tick
		bool JobPays(Ctx& c, const Sit& from, const Sit* cross, const Job& job, TickRec& t, Plan& plan)
		{
			const bool wall = from.MeshPlane && from.SlideOk;
			if (job.Gap > 0.0)
			{
				if (!wall)
					return false;
				WishAngle(from, 32, job.Gap, job.Into, plan, nullptr, nullptr);
			}
			else
			{
				Cand io;
				plan = wall && Commit(c.W, from, io) ? io.P : Coast();
			}
			Body end;
			t = Run(c.W, from, plan, &end);
			c.R.Work++;
			if (!t.Ok || t.Ended || (from.SlideOk && Along(from, t.Vx, t.Vy) < from.VAlong - 3.f))
				return false;
			if (job.Gap > 0.0 && cross && !Meets(c.W, *cross, from.GapAt(t.Origin.x, t.Origin.y), -(from.Nx * t.Vx + from.Ny * t.Vy)))
				return false;
			const Body b = Next(end, c.Live, from.Tick + 1);
			Sit at;
			InReach(c, at, b);
			Result r;
			RiseProbe = true;
			const bool pays = (at.LegFlag || at.HeadFlag) && GATE_GAP > at.Gap && Search(c, at, AIM_BUDGET, true, r, true);
			RiseProbe = false;
			return pays;
		}

		// the look ahead until the cmd's time is up: every job at the next crossing, then the crossing after it
		void AimSearch(Ctx& c, const Body& prim, const Sit& P)
		{
			const int runs = CandRuns; // the caller's assist runs only on a tick without a candidate search of its own
			const double was = RiseGap;
			while (!aim.Good && aim.Done != INT_MAX && !PastSearchTime())
			{
				const Job& job = JOBS[aim.Job];
				if (WalkOn(c, prim, P, job.Hover))
				{
					const Walk& walk = walks[job.Hover];
					aim.Cross = walk.At.Tick;
					Sit from, cross;
					RiseGap = HOVERS[job.Hover];
					InReach(c, from, walk.Before);
					InReach(c, cross, walk.At);
					TickRec t;
					Plan plan;
					++rise.AimTests;
					if (JobPays(c, from, &cross, job, t, plan))
					{
						aim.Good = true;
						break;
					}
				}
				if (PastSearchTime())
					break;
				if (++aim.Job >= JOB_COUNT)
				{
					// no approach met a line: none on the way up
					int last = INT_MAX;
					for (const Walk& k : walks)
						if (k.On)
							last = (std::min)(last, k.At.Tick);
					aim.Job = 0;
					aim.Done = last;
					if (last == INT_MAX)
						break;
				}
			}
			RiseGap = was;
			CandRuns = runs;
		}
	}

	// nearer line at the tick end: head line vs hull top, leg line vs feet (fused mul-adds and fmin / fmax as in a25e0)
	bool HeadOrLeg(const Sit& s, const TickRec& r)
	{
		const float h = s.S->P.Ducked ? 54.f : 72.f;
		const float t = fmaf(-s.Ny, r.Origin.x, s.Nx * r.Origin.y);
		const float lo = t - s.Support, hi = t + s.Support;
		auto ends = [&](const Line& l, float& za, float& zb)
		{
			if (!(fminf(hi + BAND, l.THi) >= fmaxf(lo - BAND, l.TLo)))
				return false;
			const float dt = l.THi - l.TLo, dz = l.ZHi - l.ZLo;
			za = zb = l.ZLo;
			if (0.f < dt && dz != 0.f)
			{
				const float a = l.THi < lo ? l.THi : (l.TLo > lo ? l.TLo : lo);
				const float b = l.THi < hi ? l.THi : (l.TLo > hi ? l.TLo : hi);
				za = fmaf((a - l.TLo) / dt, dz, l.ZLo);
				zb = fmaf((b - l.TLo) / dt, dz, l.ZLo);
			}
			return true;
		};
		float head = FLT_MAX, leg = FLT_MAX, za, zb;
		for (int i = 0; i < s.HeadCount; i++)
			if (ends(s.Head[i], za, zb))
				head = fminf(fabsf(fminf(zb, za) - (h + r.Origin.z)), head);
		for (int i = 0; i < s.LegCount; i++)
			if (ends(s.Leg[i], za, zb))
				leg = fminf(fabsf(r.Origin.z - fmaxf(zb, za)), leg);
		return leg > head;
	}

	bool Bounce(const World& w, const Body& prim, const Body* sec, const Switches& sw, Result& out, bool dpAlt)
	{
		const Body& live = sec ? *sec : prim;
		out = Result{};
		out.Duck = live.P.Ducked;
		if (!sw.AnyBounce())
			return false;

		const bool transition = sec != nullptr;
		Sit P = MakeSit(&prim, sec, prim.Tick);
		out.Work += transition ? 2 : 1;
		const bool acqRise = Acquire(w, P) && P.Rising;
		if (acqRise)
		{
			out.LineValid = true;
			out.Nx = P.Nx;
			out.Ny = P.Ny;
			out.Gap = P.Gap;
		}
		Ctx c{ w, sw, live, P, transition, acqRise, out, out };
		// the live tick only: the assist's nested searches run other ticks through here
		const bool liveTick = BounceGameCheck != nullptr;
		struct NearScope
		{
			explicit NearScope(bool on) { QueryNear = on; }
			~NearScope() { QueryNear = false; }
		} nearScope(liveTick);
		if (liveTick)
		{
			const bool rose = prim.Tick == aim.Last || prim.Tick == aim.Last + 1;
			const double spent = rose ? aim.Ms : 0.0;
			const float nx = acqRise ? P.Nx : aim.Nx, ny = acqRise ? P.Ny : aim.Ny;
			if (!rose || prim.P.Ducked != aim.Ducked || sw.Bounce != aim.Leg || sw.HeadBounce != aim.Head || fabsf(nx - aim.Nx) + fabsf(ny - aim.Ny) > 0.02f)
			{
				aim = Aim{};
				for (Walk& k : walks)
					k.On = k.Dry = false;
				lineAhead = 0;
			}
			else if (aim.Cross && prim.Tick >= aim.Cross)
			{
				aim = Aim{};
				aim.Done = prim.Tick;
				for (Walk& k : walks)
					k.Dry = false;
			}
			aim.Ms = spent;
			aim.Last = prim.Tick;
			aim.Ducked = prim.P.Ducked;
			aim.Leg = sw.Bounce;
			aim.Head = sw.HeadBounce;
			aim.Nx = nx;
			aim.Ny = ny;
		}
		RiseGap = liveTick && aim.Good ? HOVERS[JOBS[aim.Job].Hover] : 0.0;

		if (liveTick && rise.Cmds && prim.Tick != rise.Last && prim.Tick != rise.Last + 1)
			RiseFlush();
		const bool fresh = liveTick && (!rise.Cmds || prim.Tick != rise.Last);
		if (fresh)
		{
			if (!rise.Cmds)
				rise.Vz0 = live.P.Velocity.z;
			++rise.Cmds;
			rise.Last = prim.Tick;
			if (acqRise)
			{
				++rise.Wall;
				if (std::isnan(rise.Gap0))
					rise.Gap0 = P.Gap;
				rise.MinGap = (std::min)(rise.MinGap, P.Gap);
				if (P.HasLeg || P.HasHead)
				{
					++rise.Lines;
					rise.Wide += !(GATE_GAP > P.Gap);
				}
			}
		}

		if (acqRise)
		{
			P.LegFlag = sw.Bounce && P.HasLeg;
			P.HeadFlag = sw.HeadBounce && P.HasHead;
			Result bres;
			const bool window = (P.LegFlag || P.HeadFlag) && GATE_GAP > P.Gap;
			const bool found = window && Search(c, P, 2000, false, bres);
			if (window && fresh)
			{
				if (rise.WinAt < 0)
				{
					rise.WinAt = rise.Cmds;
					rise.WinVz = live.P.Velocity.z;
					rise.WinGap = P.Gap;
					rise.WinDucked = live.P.Ducked;
				}
				++rise.Windows;
				rise.Cands += c.Cands;
				rise.Off += c.Off;
				rise.Slow += c.Slow;
				rise.Pool += c.Pool;
				rise.Tries += c.Tries;
				rise.Near += c.Near;
				rise.NearTries += c.NearTries;
				rise.NearKept += c.NearKept;
				if (found && rise.KeptAt < 0)
					rise.KeptAt = rise.Cmds;
			}
			if (found)
			{
				if (!CommitLazy(c))
				{
					Take(out, bres);
					Log("bounce", out, P.Gap, 0.f);
					return true;
				}
				Body post;
				const TickRec tc = Run(w, P, c.Rcopy.P, &post);
				out.Work++;
				if (tc.Ok && !tc.Ended)
				{
					const Body b2 = Next(post, live, P.Tick + 1);
					Sit P2 = MakeSit(&b2, nullptr, P.Tick + 1);
					out.Work += 2;
					Result res2;
					if (Acquire(w, P2) && P2.Rising)
					{
						P2.LegFlag = sw.Bounce && P2.HasLeg;
						P2.HeadFlag = sw.HeadBounce && P2.HasHead;
						if ((P2.LegFlag || P2.HeadFlag) && GATE_GAP > P2.Gap && Search(c, P2, 600, true, res2))
						{
							const float s2 = Along(P2, res2.Pred.Vx, res2.Pred.Vy);
							const float s1 = Along(P, bres.Pred.Vx, bres.Pred.Vy) + 3.f;
							Take(out, s2 > s1 ? c.Rcopy : bres);
							if (s2 > s1)
							{
								out.Parked = true;
								out.ParkedVx = res2.Pred.Vx;
								out.ParkedVy = res2.Pred.Vy;
							}
							Log(s2 > s1 ? "approach, bounce next tick" : "bounce, next tick slower", out, s1 - 3.f, s2);
							return true;
						}
					}
				}
				Take(out, bres);
				Log("bounce", out, P.Gap, 0.f);
				return true;
			}
		}

		// no bounce this tick: walk the rest of the rise on the approach plan, gates only (d440 L651-1142)
		if (liveTick && acqRise && !transition && P.MeshPlane && P.SlideOk)
		{
			if (!aim.Good && aim.Ms < AIM_RISE_MS)
			{
				const double from = AirModel::Clock(), was = SearchUntilMs, until = from + AIM_MS;
				SearchUntilMs = was > 0.0 ? (std::min)(was, until) : until;
				AimSearch(c, prim, P);
				SearchUntilMs = was;
				aim.Ms += AirModel::Clock() - from;
				rise.AimMs = aim.Ms;
				if (aim.Good)
				{
					++rise.Aimed;
					rise.AimGap = RiseGap = HOVERS[JOBS[aim.Job].Hover];
					rise.AimEnd = JOBS[aim.Job].Gap;
					rise.AimInto = JOBS[aim.Job].Into;
					c.Status = -1;
				}
			}
			// the tick before the crossing: the shot, checked again from the real state, the others behind it
			if (aim.Good && P.Tick + 1 == aim.Cross)
			{
				const int runs = CandRuns;
				TickRec t;
				Plan plan;
				const double was = SearchUntilMs, until = AirModel::Clock() + AIM_MS, hover = RiseGap;
				SearchUntilMs = was > 0.0 ? (std::min)(was, until) : until;
				bool pays = JobPays(c, P, nullptr, JOBS[aim.Job], t, plan);
				for (int k = 0; k < JOB_COUNT && !pays && !PastSearchTime(); k++)
				{
					RiseGap = HOVERS[JOBS[k].Hover];
					pays = k != aim.Job && JobPays(c, P, nullptr, JOBS[k], t, plan);
				}
				RiseGap = hover;
				SearchUntilMs = was;
				CandRuns = runs;
				if (pays)
				{
					c.Rcopy.Type = Kind::Approach;
					c.Rcopy.P = plan;
					c.Rcopy.Pred = t;
					c.Rcopy.Why = "approach, shot";
					c.Status = 1;
				}
			}
		}
		const bool status = CommitLazy(c);
		Body twin;
		Sit PA;
		const bool gateAlt = DuckPoseGate(w, live, transition, sw, dpAlt, twin, PA, out.Work);
		const bool surfOn = sw.Leg || sw.Head;
		// unsure: gravity scale is not on Body, sign of sv_gravity alone decides
		const bool gravity = w.Rules.Gravity > 0.f;
		// with a duck pose bounce now the walk always runs: a bounce later in the main pose wins over it
		bool look = gateAlt ? gravity : gravity && status && !surfOn;
		bool found = !gravity, altFound = false;
		// the look ahead has been up this rise: a line it met is the line ahead, and a duck pose bounce now waits only for a bounce it found
		const bool met = liveTick && lineAhead > prim.Tick;
		if (liveTick && look && !transition && gateAlt != aim.Good)
		{
			look = false;
			found = !gateAlt;
		}
		if (look)
		{
			Body body = prim;
			Sit PL = P;
			Plan cur = status ? c.Rcopy.P : Coast();
			for (int i = 1; i < LOOK_CAP; i++)
			{
				if (altFound && !gateAlt)
					break;
				Body end;
				const TickRec t = Run(w, PL, cur, &end);
				out.Work++;
				if (!t.Ok || t.Ended)
				{
					found = false;
					break;
				}
				body = Next(end, live, P.Tick + i);
				PL = MakeSit(&body, nullptr, P.Tick + i);
				out.Work += 2;
				const bool ok = Acquire(w, PL);
				if (!PL.Rising)
				{
					found = false;
					break;
				}
				found = ok && ((sw.Bounce && PL.HasLeg) || (sw.HeadBounce && PL.HasHead)) && GATE_GAP > PL.Gap;
				// a leg bounce of that tick in the other pose (asm 9e2fe-9e3c0)
				Body other;
				if (!found && !altFound && dpAlt && DuckTwin(w, body, other))
				{
					Sit PD = MakeSit(&other, &body, PL.Tick);
					out.Work += 2;
					altFound = Acquire(w, PD) && PD.Rising && sw.Bounce && PD.HasLeg && GATE_GAP > PD.Gap;
				}
				cur = Coast();
				Cand io;
				if (ok && !found && PL.MeshPlane && PL.SlideOk && Commit(w, PL, io))
					cur = io.P;
				if (found)
					break;
			}
		}
		if (gateAlt && found && fresh)
			++rise.PoseLater;
		if (!found && gateAlt)
		{
			// bounce now in the duck pose (asm 9e6f9-9e77e); the no-bounce alternative stays the main pose's (CloAlt1 is shared)
			Result bres;
			const int cands = c.Cands;
			const bool kept = Search(c, PA, 2000, false, bres);
			if (fresh)
			{
				++rise.PoseWindows;
				rise.PoseCands += c.Cands - cands;
				rise.PoseKept += kept;
				if (kept && rise.KeptAt < 0)
					rise.KeptAt = rise.Cmds;
			}
			if (kept)
			{
				Take(out, bres);
				Log("bounce, duck pose", out, PA.Gap, transition ? 1.f : 0.f);
				return true;
			}
		}
		if (status && (found || altFound || surfOn || (gateAlt && met)))
		{
			Take(out, c.Rcopy);
			Log("approach", out, P.Gap, found ? 1.f : 0.f);
		}
		else if (liveTick)
			walks[0].On = false; // the next tick is not the walk's
		return out.Type != Kind::None;
	}
}
