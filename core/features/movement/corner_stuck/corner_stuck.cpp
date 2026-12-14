// Corner stuck (12-14, was wall stuck): bind held in the air near a wall's outer corner -> like a texture bug: a press locks the hull
// on the corner (the game's own move zeroes every tick, corner_stuck_search.h), or one press kept up to 8 ticks ends in the lock, or
// the steer / magnet brings the hull's edge onto the corner's. Then the lock holds while the bind is held. Runs before the rides
// (only fireman-first goes earlier), before auto bounce / jumps / strafes. The plan goes out silent (yaw on the first sub-tick step)
// and the cmd's tick is run once through the game's movement. Corners the game held the hull at are kept as spots (drawn).
#include "corner_stuck_search.h"
#include "../../../config/variables.h"

#include <algorithm>
#include <mutex>
#include <vector>

using namespace MovementInternal;

namespace
{
	struct Kept
	{
		bool Valid = false;
		bool Held = false;                   // the game's trial held it
		uint32_t Command = 0;
		LegSurf::Plan P;
		float ViewYaw = 0.f, ViewPitch = NAN, Forward = 0.f, Left = 0.f;
		uint64_t Buttons[3] = {};
	} last;

	// a run of held cmds (game's own trial held z), for the start / over lines
	struct Hang
	{
		bool On = false;
		uint32_t From = 0;
		int Cmds = 0, Refused = 0;
		Vector3D At;
	} hang;

	// one air attempt (bind held, a corner in reach) for the `attempt over` line: did the hull reach the pocket, how fast it fell then
	struct Attempt
	{
		bool On = false;
		int Cmds = 0, Holds = 0, Commits = 0, Steers = 0, Free = 0, Hangs = 0, Refused = 0;
		float MinD = FLT_MAX, PocketZ = 0.f, PocketVz = 0.f, FromVz = 0.f, FromSpeed = 0.f;
		bool Pocket = false;
		Vector3D From;
	} attempt;

	void AttemptCmd(const LegSurf::Body& body, float dist)
	{
		if (!attempt.On)
		{
			attempt = Attempt{};
			attempt.On = true;
			attempt.From = body.P.Origin;
			attempt.FromVz = body.P.Velocity.z;
			attempt.FromSpeed = TrickCore::Length2D(body.P.Velocity);
		}
		++attempt.Cmds;
		attempt.MinD = (std::min)(attempt.MinD, dist);
		if (!attempt.Pocket && dist < 0.1f)
		{
			attempt.Pocket = true;
			attempt.PocketZ = body.P.Origin.z;
			attempt.PocketVz = body.P.Velocity.z;
		}
	}

	void AttemptOver(const char* why)
	{
		if (attempt.On && attempt.Cmds >= 4)
		{
			char pocket[96] = "never in the pocket (< 0.1 u)";
			if (attempt.Pocket)
				snprintf(pocket, sizeof(pocket), "pocket at z %.1f vz %.1f", attempt.PocketZ, attempt.PocketVz);
			MESSAGE_INFO("[corner stuck] attempt over: %s | %d cmds from %.1f %.1f %.1f (%.0f u/s, vz %.0f), nearest %.3f u, %s | hold %d commit %d steer %d free %d, hangs %d, game refused %d",
				why, attempt.Cmds, attempt.From.x, attempt.From.y, attempt.From.z, attempt.FromSpeed, attempt.FromVz, attempt.MinD, pocket, attempt.Holds, attempt.Commits,
				attempt.Steers, attempt.Free, attempt.Hangs, attempt.Refused);
		}
		attempt = Attempt{};
	}

	struct Viz
	{
		bool On = false, Holding = false;
		Vector3D P;
		float ZLo = 0.f, ZHi = 0.f;
	};
	std::mutex vizMutex;
	Viz viz;

	// corners the game held the hull at for SPOT_CMDS cmds, this map (drawn with visualize, preferred in reach). vizMutex
	struct Spot
	{
		float X, Y, Z;
	};
	std::vector<Spot> spots;

	constexpr float REACH = 20.f;         // hull edge to corner edge: 4 commit ticks at 250 u/s
	constexpr int SPOT_CMDS = 16;
	constexpr double TRIAL_RETRY_MS = 3.0;  // game-trial retries of a refused lock, past the search allowance

	bool SameCorner(float x, float y, const CornerStuck::Corner& c)
	{
		return std::fabs(x - c.P.x) < 0.1f && std::fabs(y - c.P.y) < 0.1f;
	}

	bool KnownSpot(const CornerStuck::Corner& c, float z)
	{
		std::lock_guard lock(vizMutex);
		return std::any_of(spots.begin(), spots.end(), [&](const Spot& s) { return SameCorner(s.X, s.Y, c) && std::fabs(s.Z - z) < 160.f; });
	}

	void RememberSpot(const CornerStuck::Corner& c, float z)
	{
		std::lock_guard lock(vizMutex);
		for (Spot& s : spots)
			if (SameCorner(s.X, s.Y, c) && std::fabs(s.Z - z) < 32.f)
				return;
		if (spots.size() >= 64)
			spots.erase(spots.begin());
		spots.push_back({ c.P.x, c.P.y, z });
	}

	void SetViz(const Viz& v)
	{
		std::lock_guard lock(vizMutex);
		viz = v;
	}

	void HangOver(const char* why)
	{
		MovementInternal::CornerStuckHolding = false;
		if (hang.On)
			MESSAGE_INFO("[corner stuck] hang over after %d cmds (%d the game refused) at %.3f %.3f %.3f: %s", hang.Cmds, hang.Refused, hang.At.x, hang.At.y, hang.At.z, why);
		hang = Hang{};
	}

	void Off(const char* why)
	{
		HangOver(why);
		AttemptOver(why);
		last.Valid = false;
		SetViz(Viz{});
	}
}

namespace MovementInternal
{
	uint32_t CornerStuckCommand = 0;
	bool CornerStuckHolding = false;
	int CornerStuckFired = 0;

	bool CornerStuck(CUserCmd* pCommand, const PreState& pre)
	{
		CornerStuckCommand = 0;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!GET_VARIABLE(g_variables.m_mv_corner_stuck, bool) || !BindActive(g_variables.m_mv_corner_stuck_key) || !pBase)
		{
			Off("bind let go");
			return false;
		}

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		LegSurf::World w;
		LegSurf::Body body;
		if (!services || !LegSurf::BuildWorld(pawn, services, w) || !LegSurf::BodyFromPre(pre, static_cast<int>(pre.TickBase), body))
		{
			Off("no player");
			return false;
		}
		if (body.P.OnGround || !body.Walk)
		{
			Off(body.P.OnGround ? "on the ground" : "not walking (ladder / noclip)");
			return false;
		}

		// a new pawn (map change / respawn): the spots are another map's
		static uintptr_t lastPawn = 0;
		if (pawn != lastPawn)
		{
			lastPawn = pawn;
			std::lock_guard lock(vizMutex);
			spots.clear();
		}

		const double t0 = AirModel::Clock();
		const float searchMs = std::clamp(GET_VARIABLE(g_variables.m_mv_corner_stuck_search_ms, float), 0.5f, 50.f);
		// steer option: the magnet reaches out to the steer range (old approach steering), else SNAP (the user's own move brings it)
		const bool steer = GET_VARIABLE(g_variables.m_mv_corner_stuck_steer, bool);
		const float snapRange = steer ? std::clamp(GET_VARIABLE(g_variables.m_mv_corner_stuck_steer_range, float), 4.f, 64.f) : CornerStuck::SNAP;
		static std::vector<CornerStuck::Corner> corners;
		int tris = 0;
		if (!CornerStuck::FindCorners(w, body, (std::max)(REACH, snapRange), corners, tris))
		{
			Off("no outer wall corner within reach");
			return false;
		}

		CornerStuck::Hint hint;
		if (last.Valid && last.Command + 1 == pCommand->CommandNumber)
		{
			hint.Valid = true;
			hint.Held = last.Held;
			hint.P = last.P;
		}
		// corners the game held the hull at before (spots) first, then nearest; the first 2 that lock now, after a commit or by the
		// magnet / steer. Live 12-14: nearest-only steered at 1024 -1536 (never held) all session, the real corner 1024.25 -1537 is 1 u off
		std::stable_partition(corners.begin(), corners.end(), [&](const CornerStuck::Corner& c) { return KnownSpot(c, body.P.Origin.z); });
		CornerStuck::Found f;
		int chosen = -1, sims = 0;
		for (size_t i = 0; i < corners.size() && i < 2 && chosen < 0; ++i)
		{
			if (CornerStuck::Search(w, body, corners[i], hint, snapRange, t0 + searchMs, f, steer ? CornerStuck::RISE_RANGE : 0.f))
				chosen = static_cast<int>(i);
			sims += f.Sims;
			if (f.OutOfTime)
				break;
		}
		AttemptCmd(body, chosen < 0 ? corners[0].Dist : corners[chosen].Dist);
		if (chosen < 0)
		{
			++attempt.Free;
			if (hang.On)
				HangOver("no lock from here");
			last.Valid = false;
			static ULONGLONG freeLog = 0;
			if (TrickCore::Every(freeLog, 1000))
				MESSAGE_INFO("[corner stuck] free: corner %.2f %.2f %.2f u to the hull's edge%s, speed %.0f vz %.0f, %d corners, props %d read / %d left out, %d sims, %.2f ms%s", corners[0].P.x, corners[0].P.y, corners[0].Dist, corners[0].Blocked ? " (blocked: no steer)" : "",
					TrickCore::Length2D(body.P.Velocity), body.P.Velocity.z,
					static_cast<int>(corners.size()), CornerStuck::PosedRead, CornerStuck::PosedRejected, sims, AirModel::Clock() - t0, f.OutOfTime ? ", out of time" : "");
			if (GET_VARIABLE(g_variables.m_mv_corner_stuck_visualize, bool))
				SetViz(Viz{ true, false, corners[0].P, corners[0].ZLo, corners[0].ZHi });
			return false;
		}
		const CornerStuck::Corner corner = corners[chosen];

		// the plan in the cmd, one tick of it through the game's movement
		const float viewYaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.ViewAngles.y;
		TrickCore::CommandSave save;
		if (!save.Save(pCommand, viewYaw))
		{
			Off("no command");
			return false;
		}
		const CommandRecord record = Record;
		if (!LegSurf::WritePlan(pCommand, f.P, viewYaw, body.FwdNow, body.LeftNow))
		{
			save.Restore(pCommand);
			Record = record;
			Off("plan not writable");
			return false;
		}

		const auto heldBy = [](const TrialPlayer& from, const TrialPlayer& to)
			{
				return !(to.Flags & 1) && to.Origin.z == from.Origin.z && std::hypot(to.Origin.x - from.Origin.x, to.Origin.y - from.Origin.y) < 0.01f;
			};
		TrialPlayer s, a;
		const bool trial = TrialTick(pCommand, s, a) && s.Ok && a.Ok && s.HasOrigin && a.HasOrigin;
		bool gameHeld = trial && heldBy(s, a);
		const bool hold = f.Type == CornerStuck::Kind::Hold;

		// the model's lock the game refused (live 12-14: right at contact the game pushed the hull 1/32 off the face and it fell):
		// presses out from it half a degree at a time to +-6, both kinds, through the game's own trial; none: the model's plan again
		int retried = 0;
		if (hold && trial && !gameHeld)
		{
			const TrialPlayer refused = a;
			for (int i = 1; i <= 12 && !gameHeld && AirModel::Clock() < t0 + searchMs + TRIAL_RETRY_MS; ++i)
				for (int sgn = -1; sgn <= 1 && !gameHeld; sgn += 2)
					for (int cut = 0; cut <= 1 && !gameHeld; ++cut)
					{
						LegSurf::Plan alt = f.P;
						alt.Type = cut ? 2 : 1;
						alt.N = cut;
						alt.Yaw0 = alt.Yaw1 = LegSurf::Norm180(f.P.Yaw0 + sgn * 0.5f * i);
						save.Restore(pCommand);
						Record = record;
						if (!LegSurf::WritePlan(pCommand, alt, viewYaw, body.FwdNow, body.LeftNow))
							continue;
						++retried;
						TrialPlayer s2, a2;
						if (TrialTick(pCommand, s2, a2) && s2.Ok && a2.Ok && s2.HasOrigin && a2.HasOrigin && heldBy(s2, a2))
						{
							gameHeld = true;
							f.P = alt;
							s = s2;
							a = a2;
						}
					}
			if (!gameHeld)
			{
				save.Restore(pCommand);
				Record = record;
				LegSurf::WritePlan(pCommand, f.P, viewYaw, body.FwdNow, body.LeftNow);
				a = refused;
			}
			static ULONGLONG rescueLog = 0;
			if (gameHeld && TrickCore::Every(rescueLog, 250))
				MESSAGE_INFO("[corner stuck] game trial rescued the lock: yaw %.1f %s after %d trials", f.P.Yaw0, f.P.Type == 2 ? "1/64" : "whole tick", retried);
		}
		const double ms = AirModel::Clock() - t0;
		++(hold ? attempt.Holds : f.Type == CornerStuck::Kind::Commit ? attempt.Commits : attempt.Steers);

		if (hold && !gameHeld)
		{
			++hang.Refused;
			++attempt.Refused;
			static ULONGLONG refusedLog = 0;
			if (TrickCore::Every(refusedLog, 250))
				MESSAGE_INFO("[corner stuck] game did not hold (trial %d, %d retries): live - predicted d %.4f %.4f %.4f, v %.3f %.3f %.3f (predicted %.3f %.3f %.3f), ground %d, yaw %.1f of %.1f .. %.1f",
					trial ? 1 : 0, retried, a.Origin.x - f.Pred.Origin.x, a.Origin.y - f.Pred.Origin.y, a.Origin.z - f.Pred.Origin.z, a.Velocity.x, a.Velocity.y, a.Velocity.z, f.Pred.Vx, f.Pred.Vy,
					f.Pred.Vz, (a.Flags & 1) ? 1 : 0, f.P.Yaw0, f.WindowLo, f.WindowHi);
		}

		if (gameHeld)
		{
			if (!hang.On)
			{
				hang.On = true;
				hang.From = pCommand->CommandNumber;
				hang.At = a.Origin;
				++CornerStuckFired;
				++attempt.Hangs;
				MESSAGE_INFO("[corner stuck] hang start at %.3f %.3f %.3f, corner %.2f %.2f (faces %.2f %.2f / %.2f %.2f), %s press yaw %.1f in %.1f .. %.1f (%d yaws), came in at %.1f u/s vz %.1f",
					a.Origin.x, a.Origin.y, a.Origin.z, corner.P.x, corner.P.y, corner.NAx, corner.NAy, corner.NBx, corner.NBy, f.P.Type == 2 ? "1/64" : "whole tick", f.P.Yaw0,
					f.WindowLo, f.WindowHi, f.Window, TrickCore::Length2D(body.P.Velocity), body.P.Velocity.z);
			}
			++hang.Cmds;
			CornerStuckHolding = true;
			if (hang.Cmds == SPOT_CMDS)
				RememberSpot(corner, a.Origin.z);
		}
		else if (hang.On)
			HangOver(hold ? "the game moved the hull" : "no yaw holds from here");

		static ULONGLONG statusLog = 0;
		if (TrickCore::Every(statusLog, 1000))
			MESSAGE_INFO("[corner stuck] %s: corner %.2f %.2f (%.2f u to the hull's edge now), window %d, commit %d ticks to %.3f u (%d holds after), yaw %.1f, game held %d, live - predicted d %.4f %.4f %.4f, %d sims, %d tris, %d corners (props %d read / %d left out), %.2f ms%s",
				hold ? "hold" : f.Type == CornerStuck::Kind::Snap ? (!steer ? "magnet" : corner.Dist >= snapRange ? "rise steer" : "steer") : "commit", corner.P.x, corner.P.y, corner.Dist, f.Window, f.Ahead, f.Dist, f.Look, f.P.Yaw0, gameHeld ? 1 : 0,
				a.Origin.x - f.Pred.Origin.x, a.Origin.y - f.Pred.Origin.y, a.Origin.z - f.Pred.Origin.z, sims, tris, static_cast<int>(corners.size()), CornerStuck::PosedRead, CornerStuck::PosedRejected, ms, f.OutOfTime ? ", out of time" : "");

		last.Valid = true;
		last.Held = gameHeld;
		last.Command = pCommand->CommandNumber;
		last.P = f.P;
		last.ViewYaw = viewYaw;
		last.ViewPitch = pBase->ViewAngles ? pBase->ViewAngles->Angle.x : NAN;
		last.Forward = body.FwdNow;
		last.Left = body.LeftNow;
		last.Buttons[0] = pCommand->ButtonState.Value;
		last.Buttons[1] = pCommand->ButtonState.ValueChanged;
		last.Buttons[2] = pCommand->ButtonState.ValueScroll;
		CornerStuckCommand = pCommand->CommandNumber;

		if (GET_VARIABLE(g_variables.m_mv_corner_stuck_visualize, bool))
			SetViz(Viz{ true, gameHeld, corner.P, corner.ZLo, corner.ZHi });
		return true;
	}

	// RunLast: the kept plan again (a later pass rebuilt the cmd from the mouse), view pitch / sprint as the trial ran them
	bool WriteCornerStuck(CUserCmd* pCommand)
	{
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase || !last.Valid || last.Command != pCommand->CommandNumber)
			return false;
		if (pBase->ViewAngles && std::isfinite(last.ViewPitch))
		{
			*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
			pBase->ViewAngles->Angle.x = last.ViewPitch;
		}
		if (!LegSurf::WritePlan(pCommand, last.P, last.ViewYaw, last.Forward, last.Left))
			return false;
		constexpr uint64_t FIRST = IN_SPRINT;
		pCommand->ButtonState.Value = (pCommand->ButtonState.Value & ~FIRST) | (last.Buttons[0] & FIRST);
		pCommand->ButtonState.ValueChanged = (pCommand->ButtonState.ValueChanged & ~FIRST) | (last.Buttons[1] & FIRST);
		pCommand->ButtonState.ValueScroll = (pCommand->ButtonState.ValueScroll & ~FIRST) | (last.Buttons[2] & FIRST);
		TrickCore::SyncButtons(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}

	void ResetCornerStuck()
	{
		Off("reset");
		CornerStuckCommand = 0;
	}

	// the corner it goes for: its edge over the hull's height, green while the game holds the hull there; corners the game held the
	// hull at before (this map): white marks over the hull's height where it hung
	void DrawCornerStuck()
	{
		if (!GET_VARIABLE(g_variables.m_mv_corner_stuck, bool) || !GET_VARIABLE(g_variables.m_mv_corner_stuck_visualize, bool))
			return;
		Viz v;
		std::vector<Spot> known;
		{
			std::lock_guard lock(vizMutex);
			v = viz;
			known = spots;
		}
		CGameSceneNode* node = Globals::LocalPlayerPawn ? Globals::LocalPlayerPawn->GetSceneNode() : nullptr;
		if (!node)
			return;
		const Vector3D me = node->GetAbsOrigin();
		for (const Spot& s : known)
			if (std::hypot(s.X - me.x, s.Y - me.y) < 1500.f)
				TrickCore::DrawWorldLine(Vector3D(s.X, s.Y, s.Z), Vector3D(s.X, s.Y, s.Z + 72.f), Colors(230, 230, 230, 170), 1.5f);
		if (!v.On)
			return;
		const float z = me.z;
		const float lo = (std::max)(v.ZLo, z - 16.f), hi = (std::min)(v.ZHi, z + 88.f);
		if (!(hi > lo))
			return;
		const Colors color = v.Holding ? Colors(80, 255, 120, 255) : Colors(255, 210, 60, 255);
		TrickCore::DrawWorldLine(Vector3D(v.P.x, v.P.y, lo), Vector3D(v.P.x, v.P.y, hi), color, 2.f);
	}
}
