#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace LegSurf
{
	namespace
	{
		constexpr float DEG2RAD = 0.0174532924f;
		constexpr float GATE_GAP = 0.25f;
		constexpr int LOOK_CAP = 512;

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
			float Vz0 = 0.f, Gap0 = NAN, MinGap = FLT_MAX, WinGap = NAN, WinVz = 0.f;
			bool WinDucked = false;
		} rise;

		void RiseFlush()
		{
			if (rise.Cmds && rise.Wall)
				MESSAGE_INFO("[bounce] rise over: %d cmds from vz %.1f, gap first %.4f min %.4f, wall %d, line %d (gap over gate %d), searched %d (first at cmd %d, vz %.1f, gap %.4f, ducked %d): cands %d, switched off %d, slower %d, pool %d, game tries %d, near misses %d (game tries %d, kept %d), duck pose searched %d (cands %d, kept %d, waited for a later bounce %d), kept %s",
					rise.Cmds, rise.Vz0, rise.Gap0, rise.MinGap == FLT_MAX ? NAN : rise.MinGap, rise.Wall, rise.Lines, rise.Wide, rise.Windows, rise.WinAt, rise.WinVz, rise.WinGap,
					rise.WinDucked ? 1 : 0, rise.Cands, rise.Off, rise.Slow, rise.Pool, rise.Tries, rise.Near, rise.NearTries, rise.NearKept, rise.PoseWindows, rise.PoseCands, rise.PoseKept,
					rise.PoseLater, rise.KeptAt >= 0 ? "yes" : "no");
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

		bool Search(Ctx& c, const Sit& p, int budget, bool next, Result& out)
		{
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
				v.push_back({ k.P, k.R, head, spd });
				return false;
			}, b, false);
			RiseNearMisses = nullptr;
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

		if (rise.Cmds && prim.Tick != rise.Last && prim.Tick != rise.Last + 1)
			RiseFlush();
		const bool fresh = !rise.Cmds || prim.Tick != rise.Last;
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
		const bool status = CommitLazy(c);
		Body twin;
		Sit PA;
		const bool gateAlt = DuckPoseGate(w, live, transition, sw, dpAlt, twin, PA, out.Work);
		const bool surfOn = sw.Leg || sw.Head;
		// unsure: gravity scale is not on Body, sign of sv_gravity alone decides
		const bool gravity = w.Rules.Gravity > 0.f;
		// with a duck pose bounce now the walk always runs: a bounce later in the main pose wins over it
		const bool look = gateAlt ? gravity : gravity && status && !surfOn;
		bool found = !gravity, altFound = false;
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
		if (status && (found || altFound || surfOn))
		{
			Take(out, c.Rcopy);
			Log("approach", out, P.Gap, found ? 1.f : 0.f);
		}
		return out.Type != Kind::None;
	}
}
