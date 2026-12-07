#include "../shared/feature_api.h"
#include "../shared/trick_plan.h"
#include "../../../config/variables.h"

// Interium v2 Instant Descent (dump fn 0x18099cb7710, step writer 0x18099cb9480): holding the key that climbs you down,
// the tick goes in N equal pieces, the keys' move swinging +-84 deg off the ladder normal piece by piece (pitch 0), jump
// held until the last piece. N = the most pieces the game's movement keeps you on the ladder with, 3.125u lower.
namespace
{
	using namespace TrickCore;

	constexpr int MAX_PIECES = StrafePhases::MAX; // N - 1 phase steps
	constexpr float SWING = 84.f;
	constexpr float MIN_DROP = 3.125f;
	constexpr float DOWN_INPUT = -0.1f;

	struct Descent
	{
		int Pieces = 0;
		float NormalYaw = 0.f; // world
		float MoveAngle = 0.f; // the keys' direction off the view
		float Forward = 0.f, Left = 0.f;
		float StartForward = 0.f, StartLeft = 0.f;
	};
	Descent Down;

	// the view yaw that moves the keys at normal -84 (odd piece) / +84 (even)
	float PieceYaw(const Descent& d, int piece)
	{
		return WrapYaw(d.NormalYaw + ((piece & 1) ? -SWING : SWING) - d.MoveAngle);
	}

	bool Write(CUserCmd* pCommand, const Descent& d)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const int n = d.Pieces;
		if (!pBase || !pBase->ViewAngles || n < 2)
			return false;

		RemoveMovementSteps(pCommand, IN_JUMP, false);
		if (!AddStep(pCommand, IN_JUMP, true, 0.f, 0.f, 0.f, true, false, false) ||
			!AddStep(pCommand, IN_JUMP, false, static_cast<float>(n - 1) / static_cast<float>(n), 0.f, 0.f, true, false, false))
			return false;

		MovePlan move;
		move.Yaw = PieceYaw(d, 1);
		move.Forward = d.Forward;
		move.Left = d.Left;
		ApplyMove(pCommand, d.StartForward, d.StartLeft, pBase->ViewAngles->Angle.y, move, 0.f, SILENT);

		StrafePhases phases;
		for (int j = 1; j < n; ++j)
		{
			phases.When[j - 1] = static_cast<float>(j) / static_cast<float>(n);
			phases.Yaw[j - 1] = PieceYaw(d, j + 1);
		}
		phases.Count = n - 1;
		if (!ApplyPhases(pCommand, move.Yaw, phases))
			return false;

		// pitch bit 1 of the angle msg (yaw 2, SetViewYaw)
		*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 1;
		pBase->ViewAngles->Angle.x = 0.f;

		DropEmptySteps(pCommand);
		WriteHeld(pCommand, IN_JUMP, false, true);
		SyncButtons(pCommand);
		return true;
	}
}

namespace MovementInternal
{
	uint32_t DescentCommand = 0;

	bool InstantDescent(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_instant_descent, bool) || !BindActive(g_variables.m_mv_instant_descent_key) || pre.OnGround || (pre.Buttons & (IN_JUMP | IN_ATTACK | IN_SECOND_ATTACK | IN_DUCK)))
			return false;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const Vector3D normal = LadderNormal();
		if (!pBase || !pBase->ViewAngles || (normal.x == 0.f && normal.y == 0.f && normal.z == 0.f))
			return false;

		// LadderMove's climb: the wish's z less its push into the normal
		const float forward = pre.BaseForward, left = pre.BaseLeft;
		const float pitch = pre.ViewAngles.x * DEG_TO_RAD, yaw = pre.ViewAngles.y * DEG_TO_RAD;
		const float cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
		Vector3D wish(cp * cy * forward - sy * left, cp * sy * forward + cy * left, -sp * forward);
		const float length = std::sqrt(wish.x * wish.x + wish.y * wish.y + wish.z * wish.z);
		if (!(length > 1e-4f))
			return false;
		wish = Vector3D(wish.x / length, wish.y / length, wish.z / length);
		if (!(wish.z - (wish.x * normal.x + wish.y * normal.y + wish.z * normal.z) < DOWN_INPUT))
			return false;

		Descent d;
		d.NormalYaw = std::atan2(normal.y, normal.x) * RAD_TO_DEG;
		d.MoveAngle = std::atan2(left, forward) * RAD_TO_DEG;
		d.Forward = forward;
		d.Left = left;
		TickStartMove(pCommand, d.StartForward, d.StartLeft);

		CommandSave save;
		if (!save.Save(pCommand, pre.BaseYaw))
			return false;
		const float savedPitch = pBase->ViewAngles->Angle.x;
		const uint32_t savedBits = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10);

		float drop = 0.f;
		const auto works = [&](int pieces) -> bool
			{
				d.Pieces = pieces;
				TrialPlayer start, after;
				const bool ran = Write(pCommand, d) && TrialTick(pCommand, start, after);
				save.Restore(pCommand);
				pBase->ViewAngles->Angle.x = savedPitch;
				*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) = savedBits;

				if (!ran || !start.HasOrigin || !after.HasOrigin || after.MoveType != MOVETYPE_LADDER || after.LadderJumpTime != start.LadderJumpTime ||
					!(after.Origin.z < start.Origin.z - MIN_DROP))
					return false;
				drop = start.Origin.z - after.Origin.z;
				return true;
			};

		// interium: the most pieces first, else the largest that works between
		int best = 0;
		if (works(MAX_PIECES))
			best = MAX_PIECES;
		else
		{
			for (int lo = 2, hi = MAX_PIECES - 1; lo <= hi;)
			{
				const int mid = (lo + hi) / 2;
				if (works(mid))
				{
					best = mid;
					lo = mid + 1;
				}
				else
					hi = mid - 1;
			}
		}

		const uint32_t command = pCommand->CommandNumber;
		if (!best)
		{
			static ULONGLONG lastNo = 0;
			if (LogEvery(lastNo, 1000))
				MESSAGE_INFO("[ladder] instant descent: cmd %u no piece count keeps you on the ladder %.3fu lower (normal %.2f %.2f %.2f, keys %.2f/%.2f)", command, MIN_DROP,
					normal.x, normal.y, normal.z, forward, left);
			return false;
		}

		d.Pieces = best;
		Down = d;
		DescentCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ladder] instant descent: cmd %u %d pieces, %.1fu down this tick (normal yaw %.1f, keys %.2f/%.2f)", command, best, drop, d.NormalYaw, forward, left);
		return true;
	}

	// RunLast: the decided pieces on every pass over the cmd
	bool WriteInstantDescent(CUserCmd* pCommand)
	{
		if (!DescentCommand || DescentCommand != pCommand->CommandNumber || !GET_VARIABLE(g_variables.m_mv_instant_descent, bool))
			return false;

		if (!Write(pCommand, Down))
		{
			static ULONGLONG lastFail = 0;
			if (LogEvery(lastFail, 1000))
				MESSAGE_ERROR("[ladder] instant descent: cmd %u the pieces could not be written (no step room / sv_subtick_movement_view_angles off)", pCommand->CommandNumber);
			return false;
		}

		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}
}
