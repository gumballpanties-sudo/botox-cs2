#include "leg_surf.h"
#include "../shared/trick_plan.h"
#include "../texturebug/knobs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace MovementInternal
{
	bool LegSurfActive = false;
	uint32_t LegSurfHitCommand = 0;
	int LegSurfHitType = 0;
	bool LegSurfLastHead = false;
	int LegSurfRideCmds = 0;
}

namespace LegSurf
{
	namespace
	{
		using TrickCore::Field;
		using TrickCore::Read;

		struct Kept
		{
			bool Valid = false;
			uint32_t Command = 0;
			Kind Type = Kind::None;
			bool Head = false;
			bool Forced = false;    // a surf kept while its line's own bind was off: the air stuck bind's (top L128-139)
			Plan P;
			float Forward = 0.f, Left = 0.f, ViewYaw = 0.f, ViewPitch = NAN;
			uint64_t FirstButtons[3] = {};  // value / changed / scroll as the kept check's trial ran them
			TickRec Pred;
		} Last;

		void KeepView(CBaseUserCmdPB* pBase, CUserCmd* pCommand, float viewYaw)
		{
			Last.ViewYaw = viewYaw;
			Last.ViewPitch = pBase->ViewAngles ? pBase->ViewAngles->Angle.x : NAN;
			Last.FirstButtons[0] = pCommand->ButtonState.Value;
			Last.FirstButtons[1] = pCommand->ButtonState.ValueChanged;
			Last.FirstButtons[2] = pCommand->ButtonState.ValueScroll;
		}

		// a kept catch / hold: the next cmds logged against it (does the hold go on in the game, what the coast does)
		struct Follow
		{
			int Left = 0, K = 0;
			float Nx = 0.f, Ny = 0.f, Gap = 0.f;
			Vector3D From;
		} follow;

		// "[leg surf] head" = the head surf bind's own engine call
		const char* Tag = "[leg surf]";

		const char* HeadPart(int heads)
		{
			static char text[32];
			if (heads <= 0)
				return "";
			std::snprintf(text, sizeof(text), ", %d head", heads);
			return text;
		}

		// per-cmd cost split for the slow cmd line
		double trialMs = 0.0;
		int trials = 0;

		struct Stopwatch
		{
			std::chrono::steady_clock::time_point At = std::chrono::steady_clock::now();
			double Ms() const { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - At).count(); }
		};

		struct Ride
		{
			bool On = false;
			int Cmds = 0, Held = 0, Solved = 0, Commits = 0, Bounces = 0, Assists = 0, Loose = 0, Heads = 0;
			float Z0 = 0.f, Z1 = 0.f, S0 = 0.f, S1 = 0.f, Low = 0.f;
			// commit cmds: why the solve found no catch, the wall and leg lines it saw
			int Count = 0, Walls = 0, Meshes = 0, Lines = 0;
			const char* Reason[6] = {};
			int Times[6] = {};
			bool HasNear = false;
			float Near = 0.f;
		} ride;

		// the kept cmds from the first kept type 5 on, while the ride lasts
		struct Hang
		{
			bool On = false;
			int Cmds = 0, Hangs = 0, Commits = 0, Surfs = 0, Held = 0, Stopped = 0;
			float Z0 = 0.f, Z1 = 0.f, S0 = 0.f, S1 = 0.f;
			ULONGLONG Log = 0;
		} hang;

		struct Misses
		{
			ULONGLONG Last = 0;
			int Total = 0, Count = 0;
			const char* Reason[8] = {};
			int Times[8] = {};
		} miss;

		struct After
		{
			bool Ok = false;
			Vector3D Origin, Velocity;
			bool Ground = false, Walk = true, Ducked = false, Apex = false;
		};

		struct Check
		{
			bool Stable = true, WantAlt = false, Transition = false;
		};

		void RideEnd(const char* why)
		{
			if (hang.On)
			{
				MESSAGE_INFO("[airstuck] engine hang over: %d cmds (%d type 5, %d commit, %d surf, %d held z, %d stopped), z %.3f -> %.3f, %.1f -> %.1f u/s: %s", hang.Cmds, hang.Hangs,
					hang.Commits, hang.Surfs, hang.Held, hang.Stopped, hang.Z0, hang.Z1, hang.S0, hang.S1, why);
			}
			hang = Hang{};
			if (ride.On && ride.Commits > 0)
			{
				std::string reasons;
				for (int i = 0; i < ride.Count; ++i)
					reasons += (i ? "; " : "") + std::string(ride.Reason[i]) + " x" + std::to_string(ride.Times[i]);
				char nearText[32] = "none";
				if (ride.HasNear)
					std::snprintf(nearText, sizeof(nearText), "%+.3f", ride.Near);
				MESSAGE_INFO("%s ride misses: %d commit cmds, solve said: %s | wall %d (mesh %d), leg line %d, nearest feet - line %s", Tag, ride.Commits, reasons.c_str(),
					ride.Walls, ride.Meshes, ride.Lines, nearText);
			}
			if (ride.On)
			{
				MESSAGE_INFO("%s ride over: %d cmds (%d held z, %d solved, %d commit, %d bounce, %d assist, %d kept on tolerance%s), z %.3f -> %.3f, %.1f -> %.1f u/s (lowest %.1f): %s",
					Tag, ride.Cmds, ride.Held, ride.Solved, ride.Commits, ride.Bounces, ride.Assists, ride.Loose, HeadPart(ride.Heads), ride.Z0, ride.Z1, ride.S0, ride.S1, ride.Low, why);
			}
			ride = Ride{};
		}

		void RideAdd(const Result& r, const Body& body, const After& a, bool exact, double ms, const char* why)
		{
			const float speed = hypotf(a.Velocity.x, a.Velocity.y);
			if (!ride.On)
			{
				ride.On = true;
				ride.Z0 = body.P.Origin.z;
				ride.S0 = ride.Low = hypotf(body.P.Velocity.x, body.P.Velocity.y);
				MESSAGE_INFO("%s ride start: type %d%s (%s), at %.2f %.2f, z %.3f, %.1f u/s, vz %.2f, gap %.5f, wall %.3f %.3f, %d cands %d lookaheads %d queued, score %.3f, ref %.1f, work %d, %.2f ms",
					Tag, static_cast<int>(r.Type), r.Head ? " head" : "", r.Why, body.P.Origin.x, body.P.Origin.y, body.P.Origin.z, ride.S0, body.P.Velocity.z, r.Gap, r.Nx, r.Ny, LastSolve.Cands, LastSolve.Evals, LastSolve.Queued, LastSolve.Score,
					LastSolve.RefSpeed, r.Work, ms);
			}
			++ride.Cmds;
			ride.Held += a.Origin.z == body.P.Origin.z;
			ride.Solved += r.Type == Kind::Surf && std::strcmp(r.Why, "commit") != 0;
			const bool commit = r.Type == Kind::Surf && std::strcmp(r.Why, "commit") == 0;
			ride.Commits += commit;
			if (commit)
			{
				const char* k = why && *why ? why : "commit only";
				int at = 0;
				while (at < ride.Count && std::strcmp(ride.Reason[at], k) != 0)
					++at;
				if (at < ride.Count)
					++ride.Times[at];
				else if (ride.Count < 6)
				{
					ride.Reason[ride.Count] = k;
					ride.Times[ride.Count++] = 1;
				}
				ride.Walls += LastLine.Wall;
				ride.Meshes += LastLine.Mesh;
				ride.Lines += LastLine.HasLeg;
				if (LastLine.HasLeg && (!ride.HasNear || std::fabs(LastLine.LegDz) < std::fabs(ride.Near)))
				{
					ride.HasNear = true;
					ride.Near = LastLine.LegDz;
				}
			}
			ride.Bounces += r.Type == Kind::Bounce;
			ride.Assists += r.Type == Kind::Assist;
			ride.Loose += !exact;
			ride.Heads += r.Head;
			ride.Z1 = a.Origin.z;
			ride.S1 = speed;
			ride.Low = (std::min)(ride.Low, speed);
		}

		void HangAdd(const Result& r, const Body& body, const After& a, double ms)
		{
			const bool parked = r.Type == Kind::AirStuck && r.Parked;
			if (!hang.On && !parked)
				return;
			const float speed = hypotf(a.Velocity.x, a.Velocity.y);
			if (!hang.On)
			{
				hang.On = true;
				hang.Z0 = body.P.Origin.z;
				hang.S0 = hypotf(body.P.Velocity.x, body.P.Velocity.y);
				hang.Log = GetTickCount64();
				MESSAGE_INFO("[airstuck] engine hang start: %s%s, z %.3f, %.1f -> %.1f u/s predicted, vz %.2f -> %.2f, gap %.5f, wall %.3f %.3f", r.Why, r.Head ? " head" : "", body.P.Origin.z,
					hang.S0, hypotf(r.Pred.Vx, r.Pred.Vy), body.P.Velocity.z, r.Pred.Vz, r.Gap, r.Nx, r.Ny);
			}
			const bool commit = r.Type == Kind::Surf && std::strcmp(r.Why, "commit") == 0;
			++hang.Cmds;
			hang.Hangs += parked;
			hang.Commits += commit;
			hang.Surfs += r.Type == Kind::Surf && !commit;
			hang.Held += a.Origin.z == body.P.Origin.z;
			hang.Stopped += speed < 1.f;
			hang.Z1 = a.Origin.z;
			hang.S1 = speed;
			if (TrickCore::Every(hang.Log, 1000))
				MESSAGE_INFO("[airstuck] engine hang: cmd %d, held z %d, stopped %d (live 2D < 1), live 2D %.3f, z %.4f, kept by type 5 %d / commit %d / surf %d, %.2f ms", hang.Cmds,
					hang.Held, hang.Stopped, speed, a.Origin.z, hang.Hangs, hang.Commits, hang.Surfs, ms);
		}

		// one airborne stretch with the air stuck bind: why the hang search said no at the apex and where the feet came nearest a leg line
		struct AsJump
		{
			bool On = false;
			uint32_t Last = 0;
			int Cmds = 0, Picks = 0, Kept = 0, Refused = 0, Count = 0;
			const char* Reason[10] = {};
			int Times[10] = {};
			const char* Refusal = "";
			float PrevVz = 0.f;
			int ApexAt = -1, NearAt = -1;
			float ApexZ = 0.f, ApexSpeed = 0.f, ApexGap = 0.f, ApexDz = NAN;
			float NearDz = NAN, NearZ = 0.f, NearVz = 0.f, NearSpeed = 0.f, NearGap = 0.f;
			const char *ApexWhy = "", *NearWhy = "";
		} asJump;

		void AsJumpEnd(const char* why)
		{
			AsJump& j = asJump;
			if (j.On && j.Cmds > 0)
			{
				std::string reasons;
				for (int i = 0; i < j.Count; ++i)
					reasons += (i ? "; " : "") + std::string(j.Reason[i]) + " x" + std::to_string(j.Times[i]);
				MESSAGE_INFO("[airstuck] engine jump over (%s): %d cmds, type 5 picked %d / kept %d / refused %d%s%s | apex at cmd %d: z %.3f, %.1f u/s, gap %.4f, feet - leg line %+.3f, %s | nearest leg line at cmd %d: feet %+.3f, z %.3f, vz %.1f, %.1f u/s, gap %.4f, %s | %s",
					why, j.Cmds, j.Picks, j.Kept, j.Refused, j.Refused ? ", last " : "", j.Refused ? j.Refusal : "", j.ApexAt, j.ApexZ, j.ApexSpeed, j.ApexGap, j.ApexDz, j.ApexWhy,
					j.NearAt, j.NearDz, j.NearZ, j.NearVz, j.NearSpeed, j.NearGap, j.NearWhy, reasons.c_str());
			}
			j = AsJump{};
		}

		void AsJumpAdd(uint32_t command, const Body& body, const char* why)
		{
			AsJump& j = asJump;
			if (j.On && j.Last + 1 != command)
				AsJumpEnd("cmds skipped");
			const AirStuckStats& s = LastAirStuck;
			const float speed = hypotf(body.P.Velocity.x, body.P.Velocity.y), vz = body.P.Velocity.z;
			if (!j.On)
			{
				j.On = true;
				j.PrevVz = vz;
			}
			const int at = j.Cmds++;
			j.Last = command;
			int k = 0;
			while (k < j.Count && std::strcmp(j.Reason[k], why) != 0)
				++k;
			if (k < j.Count)
				++j.Times[k];
			else if (j.Count < 10)
			{
				j.Reason[j.Count] = why;
				j.Times[j.Count++] = 1;
			}
			j.Picks += s.Pick >= 0;
			const float dz = s.HasLeg ? s.FeetZ - s.LegZ : NAN;
			if (j.ApexAt < 0 && j.PrevVz > 0.f && vz <= 0.f)
			{
				j.ApexAt = at;
				j.ApexZ = body.P.Origin.z;
				j.ApexSpeed = speed;
				j.ApexGap = s.Gap;
				j.ApexDz = dz;
				j.ApexWhy = why;
			}
			if (std::isfinite(dz) && !(std::fabs(dz) >= std::fabs(j.NearDz)))
			{
				j.NearAt = at;
				j.NearDz = dz;
				j.NearZ = body.P.Origin.z;
				j.NearVz = vz;
				j.NearSpeed = speed;
				j.NearGap = s.Gap;
				j.NearWhy = why;
			}
			j.PrevVz = vz;
		}

		// why an airborne cmd was not taken, once a second
		void Miss(const char* why)
		{
			++miss.Total;
			int at = 0;
			while (at < miss.Count && std::strcmp(miss.Reason[at], why) != 0)
				++at;
			if (at < miss.Count)
				++miss.Times[at];
			else if (miss.Count < 8)
			{
				miss.Reason[miss.Count] = why;
				miss.Times[miss.Count++] = 1;
			}
			if (!TrickCore::Every(miss.Last, 1000))
				return;
			std::string text;
			for (int i = 0; i < miss.Count; ++i)
				text += (i ? "; " : "") + std::string(miss.Reason[i]) + " x" + std::to_string(miss.Times[i]);
			MESSAGE_INFO("%s not caught (%d airborne cmds): %s", Tag, miss.Total, text.c_str());
			const ULONGLONG last = miss.Last;
			miss = Misses{};
			miss.Last = last;
		}

		void ReadPlayer(C_CSPlayerPawn* pPawn, After& out, float* remainder)
		{
			const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
			const uintptr_t services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
			float origin[3];
			out.Ok = RunCommandTrial::NodeOrigin(pPawn, origin);
			out.Origin = Vector3D(origin[0], origin[1], origin[2]);
			out.Velocity = Read<Vector3D>(pawn, Field("C_BaseEntity", "m_vecAbsVelocity"), Vector3D(NAN, NAN, NAN));
			out.Ground = (Read<uint32_t>(pawn, Field("C_BaseEntity", "m_fFlags"), 0) & FL_ONGROUND) != 0;
			out.Walk = Read<uint8_t>(pawn, Field("C_BaseEntity", "m_nActualMoveType"), MovementInternal::MOVETYPE_WALK) == MovementInternal::MOVETYPE_WALK;
			out.Ducked = Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bDucked"), false);
			out.Apex = Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bJumpApexPending"), false);
			out.Ok = out.Ok && TrickCore::Finite(out.Origin) && TrickCore::Finite(out.Velocity);
			if (remainder)
				*remainder = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		}

		uint32_t startedFor = 0;
		After startState;
		float startRemainder = 0.f;

		// the player at the start of the cmd's tick as prediction has it (the pre-state origin can be the drawn one, a fraction
		// of a tick behind: every plan then lands v * that fraction off the game's own run)
		bool Start(CUserCmd* pCommand, After& out, float& remainder)
		{
			C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
			CCSPlayerController* pController = Globals::LocalPlayerController;
			if (!pCommand || !pPawn || !pController || !RunCommandTrial::Ready() || RunCommandTrial::Running())
				return false;
			if (startedFor != pCommand->CommandNumber)
			{
				startState = After{};
				if (!RunCommandTrial::CommandStart(pController, pPawn, pCommand, [&]() { ReadPlayer(pPawn, startState, &startRemainder); }))
					return false;
				startedFor = pCommand->CommandNumber;
			}
			out = startState;
			remainder = startRemainder;
			return out.Ok;
		}

		// one tick of the cmd as it is now through the game's movement
		bool Trial(CUserCmd* pCommand, After& out)
		{
			out = After{};
			C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
			CCSPlayerController* pController = Globals::LocalPlayerController;
			After at;
			float remainder = 0.f;
			if (!Start(pCommand, at, remainder))
				return false;

			std::vector<CUserCmd*> before;
			if (!RunCommandTrial::Unpredicted(pController, pPawn, pCommand, before))
				return false;

			const Stopwatch sw;
			RunCommandTrial::Run(pController, pPawn, pCommand, before, 1, [&](int) -> bool
				{
					ReadPlayer(pPawn, out, nullptr);
					return true;
				}, false);
			trialMs += sw.Ms();
			++trials;
			return out.Ok;
		}

		// pre-check a1a30: does the duck state flip this tick
		Check PreCheck(CUserCmd* pCommand, const World& w, const Body& body, bool inDuck, bool duckPose, int& work)
		{
			const bool before = body.P.Ducked;
			bool after = before;
			if (inDuck || before)
			{
				After t;
				if (pCommand && Trial(pCommand, t))
					after = t.Ducked;
				else
				{
					Plan p;
					p.Yaw0 = p.Yaw1 = FLT_MIN;
					p.Duck = inDuck;
					Body end = body;
					SimPlan(w, body, p, &end);
					after = end.P.Ducked;
				}
				++work;
			}

			const bool dp = !inDuck && duckPose;
			Check c;
			c.Transition = after != before;
			c.Stable = !c.Transition || (dp && before);
			c.WantAlt = (!before && dp) || c.Transition;
			return c;
		}

		// unsure: the game's forced duck / unduck in the air read as the sdk rule (feet move by 72 - 54, the hull top stays)
		bool Toggle(const World& w, const Body& body, Body& alt)
		{
			constexpr float SHIFT = 18.f;
			alt = body;
			if (!body.P.Ducked)
			{
				alt.P.Ducked = true;
				alt.P.Origin.z += SHIFT;
				return true;
			}

			alt.P.Ducked = false;
			alt.P.Origin.z -= SHIFT;
			CGameTrace tr{};
			const Vector3D up(alt.P.Origin.x, alt.P.Origin.y, alt.P.Origin.z + BAND);
			return TraceHull(w, alt.P.Origin, up, w.Rules.Mins, w.Rules.Maxs, tr) && !TrickCore::StartSolid(tr);
		}

		void SetLine(Result& r, const Sit& s)
		{
			r.LineValid = true;
			r.Nx = s.Nx;
			r.Ny = s.Ny;
			r.Gap = s.Gap;
		}

		// the commit hold of a sit into r (search L1170 / L1350)
		bool CommitInto(const World& w, const Sit& s, const Body& pose, Result& r)
		{
			r.Duck = pose.P.Ducked;
			SetLine(r, s);
			Cand io;
			if (!Commit(w, s, io))
				return false;
			r.Type = Kind::Surf;
			r.P = io.P;
			r.Pred = io.R;
			r.Head = false;
			r.Why = "commit";
			return true;
		}

		// search 3.7, leg only: normal pose (or the post-transition one), commit fallback, then the duck pose alternative
		const char* SurfPath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, Result& r)
		{
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, r.Work);
			Body alt;
			const Body* prim = &body;
			const Body* sec = nullptr;
			if (!pc.Stable)
			{
				if (!Toggle(w, body, alt))
					return "no room to stand";
				prim = &alt;
				sec = &body;
			}

			Sit so;
			if (Solve(w, *prim, sec, sw, r, &so, false))
				return nullptr;
			const char* why = r.Why;
			if (so.S && so.SlideOk)
				CommitInto(w, so, *prim, r);

			if (!pc.Stable || !pc.WantAlt)
				return why;

			Body twin;
			if (!Toggle(w, body, twin))
				return why;
			Sit ap;
			ap.S = &twin;
			ap.Base = &body;
			ap.Tick = body.Tick;
			r.Work += 2;
			if (!Acquire(w, ap) || !(pc.Transition || (sw.Leg && ap.HasLeg)))
				return why;
			if (GateKeep(w, r, so, sw, r.Work))
				return nullptr;
			const char* keptWhy = r.Why;
			Switches alt2 = sw;
			alt2.Head = sw.Head && pc.Transition;
			if (Solve(w, twin, &body, alt2, r, &ap, !pc.Transition))
				return nullptr;
			r.Why = keptWhy;
			if (!pc.Transition)
				return r.Type != Kind::None ? nullptr : why;

			Result r2;
			if (!ap.S || !CommitInto(w, ap, twin, r2))
				return r.Type != Kind::None ? nullptr : why;
			r2.Work = r.Work;
			r = r2;
			return nullptr;
		}

		const char* BouncePath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, Result& r)
		{
			int work = 0;
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, work);
			Body alt;
			const Body* prim = &body;
			const Body* sec = nullptr;
			if (!pc.Stable)
			{
				if (!Toggle(w, body, alt))
					return "no room to stand";
				prim = &alt;
				sec = &body;
			}
			if (!Bounce(w, *prim, sec, sw, r))
				return "rising, no bounce";
			r.Work += work;
			return nullptr;
		}

		// search L497-573, any vz, then the hang search (null = type 5). The duck alternative is left out: Acquire's coast from the
		// live body keeps its duck, so a toggled twin never gets a line (same for SurfPath's)
		const char* AirStuckPath(CUserCmd* pCommand, const World& w, const Body& body, const Switches& sw, bool inDuck, double untilMs, Result& r)
		{
			const Check pc = PreCheck(pCommand, w, body, inDuck, sw.DuckPose, r.Work);
			if (!pc.Stable)
			{
				LastAirStuck = AirStuckStats{};
				LastAirStuck.Why = "as: duck transition";
				return LastAirStuck.Why;
			}
			if (AirStuck(w, body, nullptr, r, untilMs))
				return nullptr;
			return LastAirStuck.Why && *LastAirStuck.Why ? LastAirStuck.Why : "as: nothing found";
		}

		// top 2: bit-exact, else still in the air, same duck and (hold types) z / vz near the prediction
		const char* KeepRule(const Result& r, const After& a, bool& exact, bool poseDuck)
		{
			const TickRec& q = r.Pred;
			const bool airWalk = !a.Ground && a.Walk;
			exact = airWalk == !q.Ended && a.Origin.x == q.Origin.x && a.Origin.y == q.Origin.y && a.Origin.z == q.Origin.z && a.Velocity.x == q.Vx && a.Velocity.y == q.Vy &&
				a.Velocity.z == q.Vz;
			if (exact)
				return nullptr;
			if (!airWalk)
				return "kept check: landed";
			// approach holds nothing: duck held while the game still ducks in (sim hull is instant) is fine. Other types: the held
			// button alone (game mid duck, pose the sim ran unducked) is no mismatch, z / vz below judge the hull
			if (a.Ducked != r.Duck && a.Ducked != poseDuck && r.Type != Kind::Approach)
				return "kept check: duck differs";
			const bool holdType = r.Type == Kind::Surf || r.Type == Kind::Bounce || r.Type == Kind::AirStuck;
			if (holdType && !(std::fabs(a.Velocity.z - q.Vz) < 1.f && std::fabs(a.Origin.z - q.Origin.z) < 0.02f))
				return "kept check: z / vz off";
			// top L446-449
			if (r.Type == Kind::AirStuck && !(hypotf(q.Vx, q.Vy) + 1.f > hypotf(a.Velocity.x, a.Velocity.y)))
				return "kept check: faster than the hang";
			return nullptr;
		}

		// bounce candidates of the live tick through the game's movement (BounceGameCheck), a few trials a cmd
		struct LiveCheck
		{
			CUserCmd* Cmd = nullptr;
			float ViewYaw = 0.f, Fwd = 0.f, Left = 0.f;
			bool InDuck = false;
			int Budget = 0, Checked = 0, Refused = 0, GameJudged = 0;
			bool Out = false;
			const char* FirstWhy = nullptr;
			const World* W = nullptr;
			const Body* B = nullptr;
			Vector3D FirstD;
			float FirstVz = 0.f, FirstPredVz = 0.f;
		} live;

		constexpr int BOUNCE_TRIALS = 20;
		constexpr double BOUNCE_TRIAL_MS = 2.5;

		int GameKeepsBounce(Result& r)
		{
			if (!live.Cmd || live.Budget <= 0 || trialMs > BOUNCE_TRIAL_MS)
			{
				live.Out = true;
				return -1;
			}
			--live.Budget;
			TrickCore::CommandSave save;
			if (!save.Save(live.Cmd, live.ViewYaw))
				return -1;
			const CommandRecord record = Record;
			Result q = r;
			q.Duck = r.Duck || live.InDuck;
			Plan plan = q.P;
			plan.Duck = q.Duck;
			After a;
			bool exact = false;
			const char* why = nullptr;
			if (!WritePlan(live.Cmd, plan, live.ViewYaw, live.Fwd, live.Left))
				why = "not writable";
			else if (!Trial(live.Cmd, a))
				why = "no trial";
			else
			{
				why = KeepRule(q, a, exact, r.Duck);
				// the game's tick itself: in the air, vz reset past one gravity tick, same duck rule as the keep check
				const float coastVz = live.B && live.W ? live.B->P.Velocity.z - live.W->Rules.Gravity * (1.f / 64.f) : NAN;
				const bool gameBounce = !a.Ground && a.Walk && a.Velocity.z <= RISE_VZ && coastVz - a.Velocity.z > 3.f && !(a.Ducked != q.Duck && a.Ducked != r.Duck);
				if (why && gameBounce)
				{
					why = nullptr;
					++live.GameJudged;
				}
				if (!why && !exact)
				{
					r.Pred.Ok = true;
					r.Pred.Ended = false;
					r.Pred.Origin = a.Origin;
					r.Pred.Vx = a.Velocity.x;
					r.Pred.Vy = a.Velocity.y;
					r.Pred.Vz = a.Velocity.z;
				}
			}
			save.Restore(live.Cmd);
			Record = record;
			++live.Checked;
			if (why && !live.FirstWhy)
			{
				live.FirstWhy = why;
				live.FirstD = a.Origin - q.Pred.Origin;
				live.FirstVz = a.Velocity.z;
				live.FirstPredVz = q.Pred.Vz;
				// the model's sweeps for the tick the game refused
				static ULONGLONG bumpLog = 0;
				if (live.W && live.B && TrickCore::Every(bumpLog, 300))
				{
					AirModel::BumpLog dbg;
					AirModel::Debug = &dbg;
					const TickRec re = SimPlan(*live.W, *live.B, plan);
					AirModel::Debug = nullptr;
					const Body& s = *live.B;
					char text[2048];
					int n = snprintf(text, sizeof(text), "[bounce] refused sweeps: start %.4f %.4f %.4f v %.3f %.3f %.3f ducked %d held duck %d, rerun z %.4f vz %.3f (cand z %.4f vz %.3f), game z %.4f v %.3f %.3f %.3f ducked %d:",
						s.P.Origin.x, s.P.Origin.y, s.P.Origin.z, s.P.Velocity.x, s.P.Velocity.y, s.P.Velocity.z, s.P.Ducked ? 1 : 0, (s.Held & IN_DUCK) ? 1 : 0, re.Origin.z, re.Vz,
						q.Pred.Origin.z, q.Pred.Vz, a.Origin.z, a.Velocity.x, a.Velocity.y, a.Velocity.z, a.Ducked ? 1 : 0);
					for (int i = 0; i < dbg.Count && n > 0 && n < static_cast<int>(sizeof(text)); i++)
					{
						const AirModel::Bump& b = dbg.B[i];
						n += snprintf(text + n, sizeof(text) - n, " | #%d %.4f %.4f %.4f -> %.4f %.4f %.4f f %.5f c %.5f n %.3f %.3f %.3f solid %d duck %d", i, b.From.x, b.From.y, b.From.z, b.To.x,
							b.To.y, b.To.z, b.Fraction, b.Counted, b.Normal.x, b.Normal.y, b.Normal.z, b.Solid ? 1 : 0, b.Ducked ? 1 : 0);
					}
					MESSAGE_INFO("%s", text);
				}
			}
			live.Refused += why != nullptr;
			return why ? 0 : 1;
		}
	}

	bool DuckTwin(const World& w, const Body& body, Body& alt)
	{
		return Toggle(w, body, alt);
	}

	const char* SearchTick(CUserCmd* cmd, const World& w, const Body& body, const Switches& sw, Result& r)
	{
		const bool inDuck = (body.Held & IN_DUCK) != 0;
		if (body.P.Velocity.z > RISE_VZ)
			return sw.AnyBounce() ? BouncePath(cmd, w, body, sw, inDuck, r) : "rising";
		return (sw.Leg || sw.Head) ? SurfPath(cmd, w, body, sw, inDuck, r) : "falling, leg surf off";
	}
}

namespace MovementInternal
{
	void LegSurfRun(CUserCmd* pCommand, const PreState& pre, const LegSurf::Switches& sw, bool& owns)
	{
		using namespace LegSurf;
		owns = false;
		LegSurfActive = false;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return;
		const uint32_t command = pCommand->CommandNumber;

		// a later pass over the cmd the first pass decided: the same plan (LegSurfWrite), no new search
		if (Last.Valid && Last.Command == command)
		{
			owns = LegSurfActive = true;
			return;
		}

		const bool ownedLast = Last.Valid && Last.Command + 1 == command;
		if (ownedLast && (Last.Type == Kind::Surf || Last.Type == Kind::Bounce || Last.Type == Kind::AirStuck))
		{
			LegSurfHitCommand = Last.Command;
			LegSurfHitType = static_cast<int>(Last.Forced ? Kind::AirStuck : Last.Type);
			LegSurfLastHead = Last.Head;
			LegSurfRideCmds = ride.Cmds;
		}
		Last.Valid = false;

		// search L973-974: the air stuck bind searches both lines; the binds themselves name the hits
		Switches eff = sw;
		eff.Leg = sw.Leg || sw.AirStuck;
		eff.Head = sw.Head || sw.AirStuck;
		SteerHold = !sw.AirStuck;
		if (!sw.AirStuck)
			AsJumpEnd("bind released");

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		Tag = sw.Head && !sw.Leg ? "[leg surf] head" : "[leg surf]";
		if (!(sw.Leg || sw.Head || sw.AnyBounce() || sw.AirStuck) || !pPawn || !Globals::LocalPlayerController || !pPawn->IsEntityAlive())
			return RideEnd("switched off");

		if (EdgeBugActive || PixelSurfActive || PixelRecodeActive || TextureBugActive || EdgeAssistMoves(command) || (RunHeld && !ownedLast && (eff.Leg || sw.AnyBounce())))
		{
			static ULONGLONG ownerLog = 0;
			if (TrickCore::Every(ownerLog, 1000))
				MESSAGE_INFO("[leg surf] another one has the movement: eb %d ps %d tb %d run %d assist %d", EdgeBugActive ? 1 : 0, (PixelSurfActive || PixelRecodeActive) ? 1 : 0,
					TextureBugActive ? 1 : 0, RunHeld ? 1 : 0, EdgeAssistMoves(command) ? 1 : 0);
			AsJumpEnd("another one has the movement");
			return RideEnd("another one has the movement");
		}

		if (sw.Leg && !sw.AirStuck && SurfLetGo(command, pre))
		{
			Miss("let go after a pin");
			return RideEnd("let go after a pin");
		}

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = Read<uintptr_t>(pawn, Field("C_BasePlayerPawn", "m_pMovementServices"), 0);
		World w;
		Body body;
		if (!services || !BuildWorld(pawn, services, w) || !BodyFromPre(pre, static_cast<int>(pre.TickBase), body))
			return RideEnd("no player");
		trialMs = 0.0;
		trials = 0;
		QueryMs = 0.0;
		Queries = 0;
		const Stopwatch startClock;
		{
			After at;
			float remainder = 0.f;
			if (Start(pCommand, at, remainder))
			{
				static ULONGLONG startLog = 0;
				const float off = (at.Origin - body.P.Origin).Length();
				if (off > 0.01f && TrickCore::Every(startLog, 2000))
					MESSAGE_INFO("[leg surf] tick start: pre-state origin off by %.3f from prediction's, %.3f u/s off", off, (at.Velocity - body.P.Velocity).Length());
				body.P.Origin = at.Origin;
				body.P.Velocity = at.Velocity;
				body.P.OnGround = at.Ground;
				body.P.Ducked = at.Ducked;
				body.P.ApexPending = at.Apex;
				body.Walk = at.Walk;
				if (std::isfinite(remainder))
					body.P.Remainder = remainder;
			}
		}
		const double startMs = startClock.Ms();
		if (body.P.OnGround || !body.Walk)
		{
			follow = Follow{};
			AsJumpEnd(body.P.OnGround ? "landed" : "not walking");
			return RideEnd(body.P.OnGround ? "on the ground" : "not walking");
		}

		const auto started = std::chrono::steady_clock::now();
		const bool inDuck = (pre.Buttons & IN_DUCK) != 0;
		Result r;
		r.Duck = body.P.Ducked;
		const char* why = nullptr;
		LastSolve = SolveStats{};
		LastLine = SolveLine{};
		const int runs0 = CandRuns;
		const char* asWhy = nullptr;
		bool asLate = false;
		if (sw.AirStuck)
		{
			const float capMs = std::isfinite(AirStuckVars::SearchMs) ? std::clamp(AirStuckVars::SearchMs, 0.5f, 50.f) : 7.9f;
			const double asUntil = AirModel::Clock() + capMs;
			const Stopwatch asClock;
			asWhy = AirStuckPath(pCommand, w, body, eff, inDuck, asUntil, r);
			// the allowance is the cmd's: spent on the hang search -> no surf / bounce / assist search after it
			asLate = r.Type != Kind::AirStuck && AirModel::Clock() >= asUntil;
			AsJumpAdd(command, body, asWhy ? asWhy : (r.Parked ? "type 5" : r.Why));
			const double asMs = asClock.Ms();
			const AirStuckStats& s = LastAirStuck;
			static ULONGLONG searchLog = 0, timeLog = 0;
			if (TrickCore::Every(searchLog, 1000))
				MESSAGE_INFO("[airstuck] engine search: %s (rising %d leg %d head %d, gap %.5f, prev %d), %.1f u/s in, %d cands %d kept %d tried, pick %d at %.1f u/s, verify budget left %d, work %d, %.2f ms",
					asWhy ? asWhy : "type 5", s.Rising ? 1 : 0, s.Leg ? 1 : 0, s.Head ? 1 : 0, s.Gap, s.Prev ? 1 : 0, s.Speed0, s.Cands, s.Kept, s.Tried, s.Pick, s.PickSpeed, s.BudgetLeft,
					r.Work, asMs);
			if (s.OutOfTime && TrickCore::Every(timeLog, 1000))
				MESSAGE_INFO("[airstuck] engine out of time: %.2f of %.1f ms (%s, %d cands %d tried)", asMs, capMs, asWhy ? asWhy : "type 5", s.Cands, s.Tried);
		}
		// type 5 ends the search (srch L947-949): no bounce, surf or assist this cmd
		const bool hung = r.Type == Kind::AirStuck;
		const int asWork = hung ? 0 : r.Work;
		if (!hung)
		{
			AirStuckPrevOff();
			r = Result{};
			r.Duck = body.P.Ducked;
		}
		if (hung)
			why = nullptr;
		else if (body.P.Velocity.z > RISE_VZ)
		{
			if (eff.AnyBounce())
			{
				live = LiveCheck{};
				live.Cmd = pCommand;
				live.ViewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
				live.Fwd = body.FwdNow;
				live.Left = body.LeftNow;
				live.InDuck = inDuck;
				live.Budget = BOUNCE_TRIALS;
				live.W = &w;
				live.B = &body;
				BounceGameCheck = GameKeepsBounce;
				why = BouncePath(pCommand, w, body, eff, inDuck, r);
				BounceGameCheck = nullptr;
				live.Cmd = nullptr;
				static ULONGLONG checkLog = 0;
				if (live.Checked && TrickCore::Every(checkLog, 300))
					MESSAGE_INFO("[bounce] game check: %d candidates tried, %d the game does not bounce, %d kept on the game's own bounce%s, now type %d (%s)%s, %.2f ms trials; first refused: %s, game - predicted d %.4f %.4f %.4f, vz %.2f (predicted %.2f), gap %.5f",
						live.Checked, live.Refused, live.GameJudged, live.Out ? ", out of trials" : "", static_cast<int>(r.Type), r.Why ? r.Why : "", r.Head ? " head" : "", trialMs,
						live.FirstWhy ? live.FirstWhy : "none", live.FirstD.x, live.FirstD.y, live.FirstD.z, live.FirstVz, live.FirstPredVz, r.Gap);
			}
			else
				why = "rising";
		}
		else if (eff.Leg || eff.Head)
			why = SurfPath(pCommand, w, body, eff, inDuck, r);
		else
			why = "falling, leg surf off";
		r.Work += asWork;
		const double searchMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		const double searchQueryMs = QueryMs, searchTrialMs = trialMs;
		const int searchQueries = Queries, searchTrials = trials;

		if (follow.Left > 0)
		{
			--follow.Left;
			++follow.K;
			const auto gapAt = [&](const Vector3D& p) { return follow.Gap + follow.Nx * (p.x - follow.From.x) + follow.Ny * (p.y - follow.From.y); };
			LegSurf::Plan coast;
			coast.Yaw0 = coast.Yaw1 = FLT_MIN;
			const TickRec c = SimPlan(w, body, coast);
			const Vector3D d = ownedLast ? body.P.Origin - Last.Pred.Origin : Vector3D(NAN, NAN, NAN);
			MESSAGE_INFO("[leg surf] after catch +%d: start - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), 2D %.3f, gap %.5f, coast dz %.4f gap %.5f vz %.3f, now type %d (%s) %s",
				follow.K, d.x, d.y, d.z, body.P.Velocity.z, ownedLast ? Last.Pred.Vz : NAN, hypotf(body.P.Velocity.x, body.P.Velocity.y), gapAt(body.P.Origin), body.P.Origin.z - c.Origin.z,
				gapAt(c.Origin), c.Vz, static_cast<int>(r.Type), r.Why ? r.Why : "", why ? why : "");
		}

		double assistMs = 0.0;
		if (!hung && !asLate && eff.AssistFov > 0.f && eff.MaxTicks > 0)
		{
			const Stopwatch assistClock;
			Result steer;
			Switches legOnly = eff;
			legOnly.Head = false;
			if (Assist(w, body, legOnly, r, CandRuns != runs0, steer))
				r = steer;
			assistMs = assistClock.Ms();
		}
		const bool poseDuck = r.Duck;
		r.Duck = r.Duck || inDuck;

		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		static ULONGLONG slowLog = 0;
		if (ms > 4.0 && TrickCore::Every(slowLog, 1000))
			MESSAGE_INFO("[leg surf] slow cmd: %.2f ms (start %.2f, search %.2f with %d queries %.2f ms + %d trials %.2f ms, assist %.2f with %d queries %.2f ms), work %d, %d cands, %d lookaheads, %d queued, catch in %d",
				ms, startMs, searchMs, searchQueries, searchQueryMs, searchTrials, searchTrialMs, assistMs, Queries - searchQueries, QueryMs - searchQueryMs, r.Work, LastSolve.Cands,
				LastSolve.Evals, LastSolve.Queued, LastSolve.CatchIn);

		if (r.Type == Kind::None)
		{
			const char* reason = why ? why : (r.Why && *r.Why ? r.Why : "nothing found");
			// the air stuck bind: its own reason (the surf path behind it found nothing either)
			if (asWhy)
				reason = asWhy;
			Miss(reason);
			return RideEnd(reason);
		}

		// hung at a wall across the ledge: one move straight off the wall, then no ride until the player is clear (SurfLetGo)
		if (r.Type == Kind::Surf && sw.Leg && !sw.AirStuck && r.LineValid && SurfPinned(command))
		{
			LegSurf::Plan off;
			off.Yaw0 = off.Yaw1 = atan2f(r.Ny, r.Nx) * 57.29578f;
			off.Fwd0 = off.Fwd1 = true;
			off.Duck = (pre.Buttons & IN_DUCK) != 0;
			const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
			MESSAGE_INFO("%s pinned: %.1f u/s, z %.3f, wall %.3f %.3f, at %.1f %.1f: moved off the wall", Tag, hypotf(body.P.Velocity.x, body.P.Velocity.y), body.P.Origin.z, r.Nx, r.Ny,
				body.P.Origin.x, body.P.Origin.y);
			DropSeed();
			AssistReject();
			if (WritePlan(pCommand, off, viewYaw, body.FwdNow, body.LeftNow))
			{
				owns = LegSurfActive = true;
				Last.Valid = true;
				Last.Command = command;
				Last.Type = Kind::None;
				Last.Head = false;
				Last.Forced = false;
				Last.P = off;
				Last.Forward = body.FwdNow;
				Last.Left = body.LeftNow;
				KeepView(pBase, pCommand, viewYaw);
			}
			return RideEnd("pinned at a wall across the ledge");
		}

		// keep check: the plan in the cmd, one tick of the game's movement, compared with the prediction
		const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		TrickCore::CommandSave save;
		if (!save.Save(pCommand, viewYaw))
			return RideEnd("no command");
		const CommandRecord record = Record;

		LegSurf::Plan plan = r.P;
		plan.Duck = r.Duck;
		After a;
		bool exact = false;
		const char* reject = nullptr;
		if (!WritePlan(pCommand, plan, viewYaw, body.FwdNow, body.LeftNow))
			reject = "kept check: plan not writable";
		else if (!Trial(pCommand, a))
			reject = "kept check: no trial";
		else if (a.Ground)
			reject = "kept check: plan lands (jumpbug / bhop get the cmd)"; // owning it skips jb + bhop in Movement::Run
		else
			reject = KeepRule(r, a, exact, poseDuck);

		if (hung)
		{
			asJump.Kept += !reject;
			asJump.Refused += reject != nullptr;
			if (reject)
				asJump.Refusal = reject;
		}
		if (reject)
		{
			save.Restore(pCommand);
			Record = record;
			// top RejectReset: u16 0x1b8 = 0 (seed and the air stuck prev)
			DropSeed();
			AirStuckPrevOff();
			AssistReject();
			static ULONGLONG rejectLog = 0, hangRejectLog = 0;
			if (TrickCore::Every(rejectLog, 250))
			{
				MESSAGE_INFO("[leg surf] %s: type %d (%s), live - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), ground %d/%d, ducked %d/%d, gap %.5f", reject,
					static_cast<int>(r.Type), r.Why, a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z, a.Velocity.z, r.Pred.Vz,
					a.Ground ? 1 : 0, r.Pred.Ended ? 1 : 0, a.Ducked ? 1 : 0, r.Duck ? 1 : 0, r.Gap);
			}
			if (hung && TrickCore::Every(hangRejectLog, 250))
			{
				MESSAGE_INFO("[airstuck] engine %s: live 2D %.3f predicted %.3f, live - predicted d %.4f %.4f %.4f, vz %.3f (predicted %.3f), z %.4f, gap %.5f", reject,
					hypotf(a.Velocity.x, a.Velocity.y), hypotf(r.Pred.Vx, r.Pred.Vy), a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z,
					a.Velocity.z, r.Pred.Vz, body.P.Origin.z, r.Gap);
			}
			Miss(reject);
			return RideEnd(reject);
		}

		owns = LegSurfActive = true;
		Last.Valid = true;
		Last.Command = command;
		// the pre-lip brake is no hit (indicators / detections read LegSurfHitType)
		Last.Type = r.Type == Kind::AirStuck && !r.Parked ? Kind::None : r.Type;
		// a hit = the game held z or reset vz this cmd; a commit / steer cmd just falls one gravity tick (-12.5), at the apex too
		if (Last.Type == Kind::Surf && !(a.Origin.z == body.P.Origin.z || a.Velocity.z > body.P.Velocity.z - 9.5f))
			Last.Type = Kind::None;
		Last.Head = r.Head;
		Last.P = plan;
		Last.Forward = body.FwdNow;
		Last.Left = body.LeftNow;
		KeepView(pBase, pCommand, viewYaw);
		Last.Pred = r.Pred;
		Last.Forced = r.Type == Kind::Surf && sw.AirStuck && !(r.Head ? sw.Head : sw.Leg);
		RideAdd(r, body, a, exact, ms, why);
		const bool hangStart = hung && !hang.On;
		HangAdd(r, body, a, ms);

		static ULONGLONG looseLog = 0;
		if (!exact && TrickCore::Every(looseLog, 1000))
			MESSAGE_INFO("[leg surf] kept on tolerance: type %d (%s), live - predicted d %.5f %.5f %.5f, v %.4f %.4f %.4f, keep trial %d %.2f ms", static_cast<int>(r.Type), r.Why,
				a.Origin.x - r.Pred.Origin.x, a.Origin.y - r.Pred.Origin.y, a.Origin.z - r.Pred.Origin.z, a.Velocity.x - r.Pred.Vx, a.Velocity.y - r.Pred.Vy, a.Velocity.z - r.Pred.Vz,
				trials, trialMs);

		// a catch or hold this cmd (vz reset near the hold value) or a hang's first: the next 3 cmds tell whether the game keeps it
		const bool caught = r.Type == Kind::Surf && r.Pred.Vz > -9.5f && body.P.Velocity.z <= -9.5f + 3.f;
		if ((caught || hangStart) && r.LineValid)
		{
			follow = Follow{};
			follow.Left = 3;
			follow.Nx = r.Nx;
			follow.Ny = r.Ny;
			follow.Gap = r.Gap;
			follow.From = body.P.Origin;
			if (caught)
				MESSAGE_INFO("%s catch kept (%s%s): z %.4f -> %.4f predicted, vz %.3f -> %.3f, gap %.5f -> %.5f, live z %.4f vz %.3f", Tag, r.Why, r.Head ? ", head" : "", body.P.Origin.z, r.Pred.Origin.z,
					body.P.Velocity.z, r.Pred.Vz, r.Gap, r.Gap + r.Nx * (r.Pred.Origin.x - body.P.Origin.x) + r.Ny * (r.Pred.Origin.y - body.P.Origin.y), a.Origin.z, a.Velocity.z);
		}
	}

	bool LegSurfWrite(CUserCmd* pCommand)
	{
		using namespace LegSurf;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase || !Last.Valid || Last.Command != pCommand->CommandNumber)
			return false;
		// A later pass carries the mouse moved since the first: view, pitch and walk go out as the kept check's trial ran them, as
		// WriteHeadSurf does (12-13: the yaw seam flipped step yaws by 360, a pitch move turns the wish direction)
		if (pBase->ViewAngles && std::isfinite(Last.ViewPitch))
		{
			*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
			pBase->ViewAngles->Angle.x = Last.ViewPitch;
		}
		if (!WritePlan(pCommand, Last.P, Last.ViewYaw, Last.Forward, Last.Left))
			return false;
		constexpr uint64_t FIRST = IN_SPRINT;
		pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (Last.FirstButtons[0] & FIRST);
		pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (Last.FirstButtons[1] & FIRST);
		pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (Last.FirstButtons[2] & FIRST);
		TrickCore::SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}
}
