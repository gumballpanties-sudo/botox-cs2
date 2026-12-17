#include "leg_surf_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace LegSurf
{
	namespace
	{
		constexpr double PI = 3.14159265358979323846;
		constexpr float DEG2RAD = 0.0174532924f;
		constexpr double COS90 = 6.123233995736766e-17;
		constexpr double WANT_GAP = 0.0276437494903803;
		constexpr float CATCH_MESH = 0.25f;

		// the approach being flown: target line n.p = D, its catch tick, the state expected next tick
		struct AssistPlan
		{
			int Tick = 0;
			bool Pending = false;
			float Nx = 0.f, Ny = 0.f, D = 0.f;
			int EndTick = 0, Deadline = 0;
			float Speed0 = 0.f;
			float Ex = 0.f, Ey = 0.f, Ez = 0.f, Evx = 0.f, Evy = 0.f, Evz = 0.f;
		};

		AssistPlan A;
		int Lockout = 0;
		Switches Latched;
		bool LatchSet = false;

		struct Steering
		{
			bool On = false;
			int Ticks = 0, StartTick = 0;
			float Nx = 0.f, Ny = 0.f;
			ULONGLONG LastStart = 0, LastStop = 0;
		} steering;

		bool SameSwitches(const Switches& a, const Switches& b)
		{
			return a.Leg == b.Leg && a.Bounce == b.Bounce && a.HeadBounce == b.HeadBounce && a.DuckPose == b.DuckPose && a.Accel == b.Accel && a.Quick == b.Quick && a.AssistFov == b.AssistFov && a.MaxTicks == b.MaxTicks;
		}

		bool Stop(const char* why)
		{
			if (steering.On && MovementInternal::LogEvery(steering.LastStop, 250))
				MESSAGE_INFO("[leg surf] assist stop after %d ticks (line %.3f %.3f): %s", steering.Ticks, steering.Nx, steering.Ny, why);
			steering.On = false;
			steering.Ticks = 0;
			return false;
		}

		Plan Coast()
		{
			Plan p;
			p.Yaw0 = p.Yaw1 = FLT_MIN;
			return p;
		}

		// unsure: the user's own tick = held move keys at full wish along the view yaw (analog values and subtick steps not modelled)
		Plan OwnPlan(const Body& b)
		{
			Plan p = Coast();
			const uint64_t k = b.Held;
			const float fwd = ((k & IN_FORWARD) ? 1.f : 0.f) - ((k & IN_BACK) ? 1.f : 0.f);
			const float side = ((k & IN_MOVELEFT) ? 1.f : 0.f) - ((k & IN_MOVERIGHT) ? 1.f : 0.f);
			if (fwd == 0.f && side == 0.f)
				return p;
			const float y = b.ViewYaw * DEG2RAD;
			const float c = cosf(y), s = sinf(y);
			p.Fwd0 = true;
			p.Yaw0 = p.Yaw1 = Norm180(atan2f(fwd * s + side * c, fwd * c - side * s) / DEG2RAD);
			return p;
		}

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

		TickRec Apply(const World& w, const Sit& p, Plan q, Body* end)
		{
			const Body& start = *p.S;
			q.Duck = (start.Held & IN_DUCK) != 0 || p.S->P.Ducked;
			return SimPlan(w, start, q, end);
		}

		float LineGap(const AssistPlan& ap, const Vector3D& o)
		{
			return ap.Nx * o.x + ap.Ny * o.y - 16.f * (std::fabs(ap.Nx) + std::fabs(ap.Ny)) - ap.D;
		}

		// CS2 air accel split in two halves; returns the whole, first = the half that acts before the move
		double Split(double add, double k, double& first)
		{
			const double half = k * 0.5;
			first = add <= 0.0 ? 0.0 : (std::min)(add, half);
			const double second = add <= half ? 0.0 : (std::min)(add - half, half);
			return first + second;
		}

		Plan SteerPlan(double yaw)
		{
			Plan p;
			p.Fwd0 = true;
			p.Yaw0 = Norm180(static_cast<float>(yaw));
			p.Yaw1 = 0.f;
			return p;
		}

		struct Lookahead
		{
			const World& W;
			const Body& Live;
			const Switches& Sw;
			const Result& R;
			int& Work;

			// fastest approach that can still brake before the line, else a 7/256 landing once the line is in reach
			Plan Steer(const AssistPlan& ap, const Sit& P, bool lineKnown)
			{
				const Body& p = *P.S;
				++Work;
				const double fr = W.AccelMult;
				const double gTick = W.Rules.Gravity / 64.f;
				const double K = (p.P.Ducked ? W.Rules.MaxSpeed * DUCK_WISH : W.Rules.MaxSpeed) * fr * W.Rules.AirAccelerate / 64.0;
				const double Cap = W.Rules.AirWishSpeed;
				// unsure: the brake accel cvar is encrypted in the dump; the full-tick air accel stands in for it
				const double accBase = K;
				const double nx = ap.Nx, ny = ap.Ny;
				const double vx = p.P.Velocity.x, vy = p.P.Velocity.y;
				double tx = -ny, ty = nx;
				double vt = tx * vx + ty * vy;
				if (vt < 0.0)
				{
					tx = -tx;
					ty = -ty;
					vt = -vt;
				}
				const double vn = -(nx * vx + ny * vy);
				const double gap0 = LineGap(ap, p.P.Origin);
				const double sgn = tx * ny - ty * nx < 0.0 ? 1.0 : -1.0;
				const double thr = (std::min)(accBase, Cap);
				const double alpha = std::atan2(vn, vt) * 180.0 / PI;
				const double base = std::atan2(ty, tx) * 180.0 / PI;
				const float vz0 = p.P.Velocity.z;

				const auto dvn = [&](double phi)
					{
						const double r = phi * PI / 180.0;
						double first;
						return std::sin(r) * Split(Cap - (vt * std::cos(r) + vn * std::sin(r)), K, first);
					};
				const auto move = [&](double s, double c)
					{
						double first;
						Split(Cap - (vt * c + vn * s), K, first);
						return vn / 64.0 + s * first / 64.0;
					};
				const auto airScale = [](double vz) { return vz > 0.0 && vz <= 140.0 ? 0.25 : 1.0; };
				// distance toward the line while braking the approach a from x down to floor: turning, or (Quick) straight off the wall, the whole
				// accel a tick where the turn has 30 u/s
				const auto brake = [&](double x, double floor)
					{
						double t = std::sqrt((std::max)(0.0, vt * vt + vn * vn - x * x)), a = x, dist = 0.0;
						for (int k = 1; a > floor; ++k)
						{
							// hazard: guards a frame that never brakes from spinning the cmd
							if (k > 4096)
								return 1e9;
							const double acc = airScale(vz0 - k * gTick) * accBase;
							const double r = ((Sw.Quick ? 0.0 : std::atan2(a, t) * 180.0 / PI) - 90.0) * PI / 180.0;
							const double s = std::sin(r), c = std::cos(r);
							double first;
							const double total = Split(Cap - (t * c + a * s), acc, first);
							const double dA = s * total, dT = c * total;
							if (dA >= 0.0 && (Sw.Quick || dT <= 0.0))
								return 1e9;
							dist += a / 64.0 + s * first / 64.0;
							a += dA;
							t += dT;
						}
						return dist;
					};
				const auto canStop = [&](double x)
					{
						const double rem = gap0 + (1.0 / 64.0) * (x + vn) * -0.5;
						if (x > thr && rem - 2.0 < brake(x, thr))
							return false;
						return brake(x, 0.0) <= rem - 0.25;
					};

				const double xMax = vn + dvn(alpha + 90.0);
				double target = 0.0;
				if (canStop(xMax))
					target = xMax;
				else if (canStop(0.0))
				{
					double lo = 0.0, hi = xMax;
					for (int i = 0; i < 26; ++i)
					{
						const double mid = (lo + hi) * 0.5;
						if (canStop(mid))
							lo = mid;
						else
							hi = mid;
					}
					target = lo;
				}
				else if (lineKnown)
				{
					double wantGap = WANT_GAP, bestErr = 0.0;
					Plan best;
					for (int it = 0; it < 3; ++it)
					{
						const double want = gap0 - wantGap;
						double phi;
						if (move(-1.0, COS90) > want)
							phi = -90.0;
						else if (move(1.0, COS90) < want)
							phi = 90.0;
						else
						{
							double lo = -90.0, hi = 90.0;
							for (int i = 0; i < 26; ++i)
							{
								const double mid = (lo + hi) * 0.5;
								const double r = mid * PI / 180.0;
								if (move(std::sin(r), std::cos(r)) >= want)
									hi = mid;
								else
									lo = mid;
							}
							phi = hi;
						}
						const Plan h = SteerPlan(base + sgn * phi);
						const TickRec t = Apply(W, P, h, nullptr);
						++Work;
						const double err = static_cast<double>(LineGap(ap, t.Origin)) - WANT_GAP;
						if (it == 0 || std::fabs(err) < std::fabs(bestErr))
						{
							best = h;
							bestErr = err;
						}
						if (!t.Ok || t.Ended || (err >= -0.0003 && err <= 0.0005))
							break;
						wantGap -= err;
					}
					return best;
				}

				const double d = target - vn;
				double phi;
				const double out = Sw.Quick ? -90.0 : alpha - 90.0;
				if (d < dvn(out))
					phi = out;
				else if (d > dvn(alpha + 90.0))
					phi = alpha + 90.0;
				else
				{
					double lo = out - alpha, hi = 90.0;
					for (int i = 0; i < 26; ++i)
					{
						const double mid = (lo + hi) * 0.5;
						if (dvn(alpha + mid) >= d)
							hi = mid;
						else
							lo = mid;
					}
					phi = alpha + hi;
				}
				return SteerPlan(base + sgn * phi);
			}

			// modes: 0 continue, 1 re-plan, 2 start, 3 plan only, 4 own flight catches?, 5 own flight reaches a catch gate?
			bool Run(AssistPlan& ap, Result& out, int mode)
			{
				const int tick = Live.Tick;
				const bool steer = (mode & 6) != 4;
				if ((mode == 0) == ((mode & 6) == 4))
					ap.Deadline = 0;
				if (Sw.MaxTicks <= 0)
					return false;
				const int first = mode == 3 ? 1 : 0;
				const bool surfOn = Sw.Leg;
				const bool inDuck = (Live.Held & IN_DUCK) != 0;
				Switches nested = Sw;
				nested.Accel = false;
				nested.AssistFov = 0.f;
				nested.MaxTicks = 0;
				bool lineSeen = false;
				Body cur = Live;

				for (int i = 0; i < Sw.MaxTicks; ++i)
				{
					const int at = tick + i;
					cur.Tick = at;
					const float vz = cur.P.Velocity.z;
					if (!surfOn && vz <= RISE_VZ)
						return false;

					// the clone never flips the duck, so the pose pre-check is stable on every lookahead tick
					Sit P;
					P.S = &cur;
					P.Tick = at;
					bool acq = false;
					if (i != 0 && (vz <= RISE_VZ ? surfOn : Sw.AnyBounce()))
					{
						Work += 2;
						acq = Acquire(W, P);
					}

					bool catchHere = false;
					Result r2;
					if (vz <= RISE_VZ && acq)
					{
						const bool useLeg = Sw.Leg && (P.HasLeg || (!P.MeshPlane && !P.GroundFound));
						catchHere = useLeg && (P.Gap < BAND || (P.MeshPlane ? P.Gap < CATCH_MESH : P.GroundFound));
					}
					if (vz > RISE_VZ && acq)
					{
						// check-only bounce: true where its bounce search would start
						catchHere = P.Rising && ((Sw.Bounce && P.HasLeg) || (Sw.HeadBounce && P.HasHead)) && P.Gap < CATCH_MESH;
						if (!catchHere)
						{
							Bounce(W, cur, nullptr, Sw, r2);
							Work += r2.Work;
						}
					}
					if (i == first && catchHere)
					{
						ap.EndTick = at;
						return false;
					}

					if (catchHere)
					{
						ap.EndTick = at;
						if (mode == 5)
							return false;
						const SolveStats stats = LastSolve;
						Result res;
						{
							NestedSearch keep;
							SearchTick(nullptr, W, cur, nested, res);
						}
						LastSolve = stats;
						res.Duck = res.Duck || inDuck;
						Work += res.Work;
						const bool typeHold = res.Type == Kind::Surf || res.Type == Kind::Bounce || res.Type == Kind::SurfGlue;
						const bool hold = res.Parked || typeHold;
						bool ok = hold;
						if (steer && hold)
						{
							Sit Q = P;
							Body twin;
							if (res.Duck != (inDuck || cur.P.Ducked))
							{
								Q = Sit{};
								Work += 2;
								if (DuckTwin(W, cur, twin))
								{
									Q.S = &twin;
									Q.Base = &cur;
									Q.Tick = at;
									Acquire(W, Q);
								}
							}
							const float vx = typeHold ? res.Pred.Vx : res.ParkedVx;
							const float vy = typeHold ? res.Pred.Vy : res.ParkedVy;
							const float spd = Q.SlideOk ? cosf(Q.SlideYaw * DEG2RAD) * vx + sinf(Q.SlideYaw * DEG2RAD) * vy : hypotf(vx, vy);
							ok = Sw.Quick || spd >= ap.Speed0 + -3.f;
						}
						return ok;
					}

					Plan st = Coast();
					TickRec rec;
					Body end;
					if (i == 0 && mode >= 3)
						rec = SimPlan(W, cur, R.Type == Kind::None ? OwnPlan(cur) : R.P, &end);
					else
					{
						const bool tryCommit = i != first && acq;
						bool tbLine = P.SlideOk && tryCommit && vz <= RISE_VZ;
						bool committed = false;
						if (tbLine)
						{
							Cand io;
							committed = Commit(W, P, io);
							if (committed)
							{
								r2.Type = Kind::Surf;
								r2.P = io.P;
							}
						}
						if (tryCommit && vz > RISE_VZ)
						{
							tbLine = r2.LineValid;
							committed = r2.Type != Kind::None;
						}
						if (steer)
						{
							// Quick: a wall the commit has no plan for yet is steered at on
							if (Sw.Quick && vz <= RISE_VZ && !committed)
								tbLine = false;
							if (tbLine != committed)
								return false;
							if (lineSeen && !tbLine)
								return false;
							if (tbLine && !lineSeen)
								ap.Deadline = at;
						}
						if (r2.Type != Kind::None)
							st = r2.P;
						const bool noSteer = !steer || committed;
						if (!noSteer)
							st = Steer(ap, P, i == 0 ? R.LineValid : acq);
						if (committed || steer)
							rec = Apply(W, P, st, &end);
						else
							rec = SimPlan(W, cur, OwnPlan(cur), &end);
						lineSeen = lineSeen || tbLine;
						if (!noSteer && !Sw.Quick && hypotf(rec.Vx, rec.Vy) < hypotf(cur.P.Velocity.x, cur.P.Velocity.y) - 3.f)
							return false;
					}

					++Work;
					if (i == 0 && steer)
					{
						ap.Ex = rec.Origin.x;
						ap.Ey = rec.Origin.y;
						ap.Ez = rec.Origin.z;
						ap.Evx = rec.Vx;
						ap.Evy = rec.Vy;
						ap.Evz = rec.Vz;
						if (mode != 3)
						{
							const int work = out.Work;
							out = Result{};
							out.Type = Kind::Assist;
							out.Duck = P.S->P.Ducked;
							out.P = st;
							out.Pred = rec;
							out.LineValid = true;
							out.Nx = ap.Nx;
							out.Ny = ap.Ny;
							out.Gap = LineGap(ap, Live.P.Origin);
							out.Work = work;
							out.Why = mode == 0 ? "assist" : "assist re-plan";
							if (mode == 0)
								return rec.Ok && !rec.Ended;
						}
					}
					if (!rec.Ok || rec.Ended)
						return false;
					cur = Next(end, Live, at + 1);
				}
				return false;
			}
		};

		// far wall sweep: hull rays over +-fov around the flight (or the view when still), the start ray turns each tick
		void Sweep(const World& w, const Body& body, const Switches& sw, AssistPlan& ap, int& work)
		{
			const Vector3D& o = body.P.Origin;
			const Vector3D& v = body.P.Velocity;
			const float spd = hypotf(v.x, v.y);
			const float yaw = spd > 0.f ? static_cast<float>(atan2f(v.y, v.x) * 180.0 / PI) : body.ViewYaw;
			// unsure: the reach floor cvar is encrypted in the dump, read as the player's max speed
			const float reach = (1.f / 64.f) * fmaxf(w.Rules.MaxSpeed, spd) * static_cast<float>(sw.MaxTicks);
			Vector3D mins(-16.f, -16.f, 0.f);
			const Vector3D maxs(16.f, 16.f, body.P.Ducked ? 54.f : 72.f);
			const float t = static_cast<float>(sw.MaxTicks) / 64.f;
			const float drop = fmaxf(0.f, -(t * (v.z + -0.5f * w.Rules.Gravity * t)));
			CGameTrace down{};
			if (TraceHull(w, o, Vector3D(o.x, o.y, o.z - drop), mins, maxs, down) && !TrickCore::StartSolid(down))
				mins.z -= fmaxf(0.f, down.Fraction * drop - 1.f / 32.f);

			const double step = 2.0 * std::atan(16.0 / reach) * 180.0 / PI;
			const float nf = ceilf(static_cast<float>(sw.AssistFov / step));
			++work;
			// hazard: a NaN or near-zero step would trace thousands of rays
			if (!(nf >= 1.f && nf <= 1024.f))
				return;
			const int n = static_cast<int>(nf);
			for (int i = 0; i < 2 * n + 1 && !ap.Tick; ++i)
			{
				const int k = (body.Tick + i) % (2 * n + 1) - n;
				const float a = DEG2RAD * (yaw + static_cast<float>(k) * sw.AssistFov / static_cast<float>(n));
				const float dx = cosf(a), dy = sinf(a);
				CGameTrace tr{};
				if (!TraceHull(w, o, Vector3D(o.x + reach * dx, o.y + reach * dy, o.z), mins, maxs, tr))
					continue;
				const bool solid = TrickCore::StartSolid(tr);
				const float nl = hypotf(tr.Normal.x, tr.Normal.y);
				if (!(solid || tr.Fraction < 1.f) || nl < 0.5f || std::fabs(tr.Normal.z) > 0.2f || solid)
					continue;
				const float nx = tr.Normal.x / nl, ny = tr.Normal.y / nl;
				ap.D = nx * o.x + ny * o.y - 16.f * (std::fabs(nx) + std::fabs(ny)) - (1.f / 32.f - reach * tr.Fraction * (nx * dx + ny * dy));
				ap.Nx = nx;
				ap.Ny = ny;
				ap.Speed0 = spd;
				ap.Tick = body.Tick;
			}
		}
	}

	bool Assist(const World& w, const Body& body, const Switches& sw, const Result& found, bool candsRan, Result& out)
	{
		const int tick = body.Tick;
		if (!LatchSet || !SameSwitches(sw, Latched))
		{
			Latched = sw;
			LatchSet = true;
			A = AssistPlan{};
			Lockout = 0;
		}
		if (!(sw.MaxTicks > 0 && sw.AssistFov > 0.f))
			return Stop("switched off");

		AssistPlan ap = A;
		A = AssistPlan{};
		if (ap.Tick != 0 && ap.Tick < tick)
			Lockout = ap.EndTick;

		const Vector3D& o = body.P.Origin;
		const Vector3D& v = body.P.Velocity;
		if (body.P.OnGround || !body.Walk)
			return Stop("landed");
		if (!sw.Leg && !(v.z > RISE_VZ && sw.AnyBounce()))
			return Stop("switch off for this flight");
		if (found.Type == Kind::Surf || found.Type == Kind::Bounce || found.Type == Kind::SurfGlue)
			return Stop("caught");

		int work = 0;
		Result steer;
		steer.Duck = body.P.Ducked;
		Lookahead look{ w, body, sw, found, work };

		const auto store = [&](int mode) -> bool
			{
				ap.Tick = tick + 1;
				A = ap;
				if (steer.Type != Kind::Assist)
					return Stop("no steering tick");
				out = steer;
				out.Work = found.Work + work;
				if (!steering.On)
				{
					steering.On = true;
					steering.Ticks = 0;
					steering.StartTick = tick;
					steering.Nx = ap.Nx;
					steering.Ny = ap.Ny;
					if (MovementInternal::LogEvery(steering.LastStart, 250))
						MESSAGE_INFO("[leg surf] assist start: line %.3f %.3f gap %.3f, catch tick +%d, own approach from +%d, %.1f u/s, mode %d, work %d", ap.Nx, ap.Ny, out.Gap,
							ap.EndTick - tick, ap.Deadline ? ap.Deadline - tick : -1, ap.Speed0, mode, work);
				}
				++steering.Ticks;
				return true;
			};

		if (ap.Tick == tick && tick < ap.EndTick)
		{
			if (ap.Deadline != 0 && tick >= ap.Deadline)
			{
				Lockout = ap.EndTick;
				return Stop("own approach takes over");
			}
			const bool moved = !(o.x == ap.Ex && o.y == ap.Ey && o.z == ap.Ez && v.x == ap.Evx && v.y == ap.Evy);
			if (ap.Pending)
			{
				if (candsRan || moved)
					return Stop(moved ? "planned flight moved" : "search ran candidates");
				AssistPlan z;
				if (look.Run(z, steer, 4))
					return Stop("own flight catches");
				ap.Pending = false;
				return look.Run(ap, steer, 0) ? store(0) : Stop("planned steer tick lands");
			}
			if (candsRan && moved)
				return Stop("moved and search ran candidates");
			return look.Run(ap, steer, moved ? 1 : 0) ? store(moved ? 1 : 0) : Stop(moved ? "re-plan lost the catch" : "steer tick lands");
		}
		if (candsRan || tick <= Lockout)
			return Stop(candsRan ? "search ran candidates" : "lockout");

		ap = AssistPlan{};
		const float spd = hypotf(v.x, v.y);
		if (found.LineValid)
		{
			ap.Nx = found.Nx;
			ap.Ny = found.Ny;
			ap.D = ap.Nx * o.x + ap.Ny * o.y - 16.f * (std::fabs(ap.Nx) + std::fabs(ap.Ny)) - found.Gap;
			ap.Tick = tick;
			ap.Speed0 = spd;
		}
		else
			Sweep(w, body, sw, ap, work);
		if (!ap.Tick)
			return Stop("no line in reach");

		if (!found.LineValid)
		{
			AssistPlan z;
			look.Run(z, steer, 5);
			if (z.EndTick == 0)
				return look.Run(ap, steer, 2) ? store(2) : Stop("no catch ahead");
		}
		if (look.Run(ap, steer, 3))
		{
			ap.Tick = tick + 1;
			ap.Pending = true;
			A = ap;
			static ULONGLONG planLog = 0;
			if (MovementInternal::LogEvery(planLog, 500))
				MESSAGE_INFO("[leg surf] assist planned: line %.3f %.3f, catch tick +%d, %.1f u/s, work %d", ap.Nx, ap.Ny, ap.EndTick - tick, ap.Speed0, work);
			return false;
		}
		if (ap.EndTick == tick + 1 && look.Run(ap, steer, 2))
		{
			AssistPlan z;
			if (!look.Run(z, steer, 4))
				return store(2);
		}
		return Stop("no catch ahead");
	}

	void AssistReject()
	{
		if (A.Tick)
			Lockout = A.EndTick;
		A = AssistPlan{};
		Stop("kept check rejected");
	}
}
