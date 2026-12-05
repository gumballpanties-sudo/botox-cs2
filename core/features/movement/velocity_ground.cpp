// CALL SITE: movement.cpp Movement::Run right after `TrackFall(pCommand->CommandNumber, Pre);` (velocity runs slow walk first) -> SlowWalk(pCommand, Pre);
// CALL SITE: movement.cpp Movement::Run right before `JumpBug(pCommand, Pre);` -> EdgeJump(pCommand, Pre); EdgeStop(pCommand, Pre);
// CALL SITE: movement.cpp Movement::RunPost (solace's line, keep) -> QuickStop(pCommand);
// CALL SITE: movement.cpp Movement::RunPost right after `QuickStop(pCommand);` -> FastLadder(pCommand);
// CALL SITE: movement.cpp Movement::RunLast -> DELETE `SlideWalk(pCommand);` and `WatchSlowWalk(pCommand);` (slow walk = SlowWalk in Run, velocity's order)
// velocity impl\slowwalk.cpp (slow walk + quick stop), impl\edgejump.cpp, impl\edgestop.cpp, impl\fastladder.cpp
#include "velocity_movement.h"
#include "../../config/variables.h"

namespace
{
	constexpr uint8_t MOVETYPE_LADDER_V = 9;

	// a hull trace whose result is only read when the trace ran
	bool Hull(const char* caller, const Vector3D& start, const Vector3D& end, const Vector3D& mins, const Vector3D& maxs, CGameTrace& trace)
	{
		trace = CGameTrace{};
		return TimedTraceHull(caller, start, end, mins, maxs, &trace);
	}

	// no standable ground under the hull ticks_ahead ticks along the velocity
	bool CheckEdge(const PreState& pre, int ticksAhead, float standable)
	{
		Vector3D predicted = pre.Origin;
		predicted.x += pre.Velocity.x * TICK_INTERVAL * static_cast<float>(ticksAhead);
		predicted.y += pre.Velocity.y * TICK_INTERVAL * static_cast<float>(ticksAhead);

		const Vector3D start(predicted.x, predicted.y, predicted.z + 2.f);
		const Vector3D end(predicted.x, predicted.y, predicted.z - 4.f);

		CGameTrace trace;
		if (!Hull("velocity edge", start, end, pre.Mins, pre.Maxs, trace))
			return false;

		return trace.Fraction >= 1.f || trace.Normal.z < standable;
	}

	uint64_t KeysFor(float forward, float left)
	{
		uint64_t keys = 0;
		if (forward > 0.f)
			keys |= IN_FORWARD;
		else if (forward < 0.f)
			keys |= IN_BACK;

		if (left > 0.f)
			keys |= IN_MOVELEFT;
		else if (left < 0.f)
			keys |= IN_MOVERIGHT;

		return keys;
	}

	float BaseYaw(CUserCmd* pCommand, const PreState& pre)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		return pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.BaseYaw;
	}

	// slowwalk.cpp quickstop::on_create_move, on the cmd's first pass
	bool DecideQuickStop(CUserCmd* pCommand, CounterLatch& out)
	{
		if (!GET_VARIABLE(g_variables.m_mv_quick_stop, bool))
			return false;

		// Pre is this cmd's (Run built it), no velocity feature after it in velocity's order took the move (edge stop)
		if (!Record.Valid || Record.Command != pCommand->CommandNumber || Record.MoveSet)
			return false;

		const PreState& pre = Pre;
		// interium "on land": the tick the hull lands in (this tick's landing only) counts as a ground tick
		Landing land;
		const bool landing = !pre.OnGround && GET_VARIABLE(g_variables.m_mv_quick_stop_on_land, bool) && PredictLanding(pre, false, land);
		if (!pre.OnGround && !landing)
			return false;

		// Leave jumps (bhop), ladders and noclip alone.
		if (pre.Buttons & IN_JUMP)
			return false;

		// Only when no movement key is held (checked on the buttons, not on forward/left which other features may have touched).
		if (pre.Buttons & MOVE_KEYS)
			return false;

		const Vector3D& vel = pre.Velocity;
		const float speed = std::sqrtf(vel.x * vel.x + vel.y * vel.y);
		if (speed < 10.f)
			return false;

		const float maxSpeed = pre.MaxSpeed;

		// Push straight against the velocity. Scale the push down near the end
		// so one tick of ground accel can't overshoot into moving backwards.
		const float accelPerTick = ConVarFloat("sv_accelerate", 5.5f) * std::fmaxf(maxSpeed, 1.f) * TICK_INTERVAL * pre.SurfaceFriction;
		const float magnitude = accelPerTick > 0.001f ? std::clamp(speed / accelPerTick, 0.f, 1.f) : 1.f;

		const float againstYaw = std::atan2f(vel.y, vel.x) * RAD_TO_DEG + 180.f;
		// Movement is relative to the cmd's viewangles (anti-aim safe).
		const float rel = (againstYaw - BaseYaw(pCommand, pre)) * DEG_TO_RAD;
		out.Forward = std::clamp(std::cosf(rel) * magnitude, -1.f, 1.f);
		out.Left = std::clamp(std::sinf(rel) * magnitude, -1.f, 1.f);
		out.Speed = speed;
		return true;
	}
}

namespace MovementInternal
{
	CounterLatch Quick;

	void SlowWalk(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_slow_walk, bool) || !VelocityKey(g_variables.m_mv_slow_walk_key))
			return;

		if (!pre.OnGround)
			return;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const float forwardMove = pBase->ForwardMove;
		const float sideMove = pBase->SideMove;

		if (forwardMove == 0.f && sideMove == 0.f)
			return;

		const float targetRatio = GET_VARIABLE(g_variables.m_mv_slow_walk_speed, float) / 100.f;
		const float moveLength = std::sqrtf(forwardMove * forwardMove + sideMove * sideMove);

		if (moveLength < 0.001f)
			return;

		const float scaled = std::fminf(moveLength, targetRatio);
		VelocityMove(pCommand, (forwardMove / moveLength) * scaled, (sideMove / moveLength) * scaled, true);

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[velocity] slow walk: cmd %u move %.2f/%.2f -> %.2f/%.2f (%.0f%%), speed %.1f",
				pCommand->CommandNumber, forwardMove, sideMove, (forwardMove / moveLength) * scaled, (sideMove / moveLength) * scaled, targetRatio * 100.f, Speed2D(pre.Velocity));
	}

	void QuickStop(CUserCmd* pCommand)
	{
		if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd)
			return;

		const uint32_t command = pCommand->CommandNumber;
		if (!Quick.Valid || Quick.Command != command)
		{
			Quick = CounterLatch{};
			Quick.Valid = true;
			Quick.Command = command;
			Quick.Active = DecideQuickStop(pCommand, Quick);

			static ULONGLONG lastLog = 0;
			if (Quick.Active && LogEvery(lastLog, 1000))
				MESSAGE_INFO("[velocity] quick stop: cmd %u %s speed %.1f -> counter %.2f/%.2f", command, Pre.OnGround ? "ground" : "landing", Quick.Speed, Quick.Forward, Quick.Left);
		}

		if (!Quick.Active)
			return;

		QuickStopCommand = command;

		// CS2 moves you from the subtick analog impulses, not the base fields: a step at the start of the tick sets the impulse
		VelocityMove(pCommand, Quick.Forward, Quick.Left, false);
	}

	// interium EdgeJump (0x18099cbec50): the game's movement says this tick walks off (ground before, air after), then halves the
	// tick (64 moments) for the last one a jump still runs at, the jump tapped there: the most distance from the very edge.
	// Stairs the game steps down keep you on the ground and are no edge. Without the game's movement: hull traces.
	void EdgeJump(CUserCmd* pCommand, const PreState& pre)
	{
		const bool edgeKey = GET_VARIABLE(g_variables.m_mv_edge_jump, bool) && VelocityKey(g_variables.m_mv_edge_jump_key);
		const bool longKey = GET_VARIABLE(g_variables.m_mv_long_jump, bool) && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump, bool) && VelocityKey(g_variables.m_mv_long_jump_key);
		const bool miniKey = GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && GET_VARIABLE(g_variables.m_mv_mini_jump_edge_jump, bool) && VelocityKey(g_variables.m_mv_mini_jump_key);
		if (!edgeKey && !longKey && !miniKey)
			return;

		const uint32_t command = pCommand->CommandNumber;
		const bool ladders = (edgeKey && GET_VARIABLE(g_variables.m_mv_edge_jump_ladder, bool)) || (longKey && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump_ladder, bool));
		if (LadderEdgeJump(pCommand, pre, ladders))
			return;

		if (!pre.OnGround || (pre.Buttons & IN_JUMP) || MoveTypeNow() != MOVETYPE_WALK)
			return;

		if (Speed2D(pre.Velocity) < 1.f)
			return;

		float when = 0.f;
		const char* how = "game";
		bool onto = false;
		TrialPlayer start, after;
		if (TrialTick(pCommand, start, after))
		{
			// off the top of a ladder (user 12-05): walking off the edge onto the ladder below is ground -> ladder, csgo's "not on
			// ground after" jumped there too; a ladder walked into from its floor climbs (vz > 0) or keeps the ground; off its top you hang on it going down
			onto = ladders && after.MoveType == MOVETYPE_LADDER && after.Velocity.z <= 1.f && !(after.Flags & FL_ONGROUND);
			if (ladders && after.MoveType == MOVETYPE_LADDER && !onto)
			{
				static ULONGLONG lastLadder = 0;
				if (LogEvery(lastLadder, 1000))
					MESSAGE_INFO("[jump] edge jump: cmd %u walks onto a ladder, not off its top (vz after %.1f, ground after %d): no jump", pCommand->CommandNumber,
						after.Velocity.z, (after.Flags & FL_ONGROUND) ? 1 : 0);
			}
			if (!(start.Flags & FL_ONGROUND) || (after.Flags & FL_ONGROUND) || (after.MoveType != MOVETYPE_WALK && !onto))
				return;

			TrialPlayer probe;
			if (!TrialJumpAt(pCommand, 0.f, probe))
			{
				static ULONGLONG lastNo = 0;
				if (LogEvery(lastNo, 1000))
					MESSAGE_INFO("[jump] edge jump: cmd %u walks off, but a jump at 0 does not run (vz after %.1f)", command, probe.Velocity.z);
				return;
			}

			int lo = 0, hi = 64;
			while (hi - lo > 1)
			{
				const int mid = (lo + hi) / 2;
				if (TrialJumpAt(pCommand, static_cast<float>(mid) / 64.f, probe))
					lo = mid;
				else
					hi = mid;
			}

			when = static_cast<float>(lo) / 64.f;
		}
		else
		{
			how = "trace";
			const float standable = ConVarFloat("sv_standable_normal", 0.7f);
			const float step = ConVarFloat("sv_stepsize", 18.f);
			const auto grounded = [&](float t) -> bool
			{
				Vector3D at = pre.Origin + pre.Velocity * (TICK_INTERVAL * t);
				at.z = pre.Origin.z;
				CGameTrace trace;
				return Hull("velocity edge jump", Vector3D(at.x, at.y, at.z + 2.f), Vector3D(at.x, at.y, at.z - step - 2.f), pre.Mins, pre.Maxs, trace) &&
					trace.Fraction < 1.f && trace.Normal.z >= standable;
			};

			if (!grounded(0.f))
				return;

			int k = 1;
			while (k <= 16 && grounded(static_cast<float>(k) / 16.f))
				k++;
			if (k > 16)
				return;

			float lo = static_cast<float>(k - 1) / 16.f, hi = static_cast<float>(k) / 16.f;
			for (int i = 0; i < 4; i++)
			{
				const float mid = (lo + hi) * 0.5f;
				(grounded(mid) ? lo : hi) = mid;
			}

			when = std::floor(lo * 64.f) / 64.f;
		}

		TakeOver(pCommand, IN_JUMP, false);
		AddButtonStep(pCommand, IN_JUMP, true, when);
		AddButtonStep(pCommand, IN_JUMP, false, when);
		DropRecorded(pCommand, IN_JUMP, true);
		NoteJumpPress(command, when);
		EdgeJumpCommand = command;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 300))
			MESSAGE_INFO("[jump] edge jump: cmd %u leaves the ground this tick (%s), jump tapped at %.4f (speed %.1f)%s%s%s", command, how, when, Speed2D(pre.Velocity),
				longKey ? ", long jump key" : "", miniKey ? ", mini jump key" : "", onto ? ", onto the ladder below (top of it)" : "");
	}
	void EdgeStop(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_edge_stop, bool) || !VelocityKey(g_variables.m_mv_edge_stop_key))
			return;

		if (GET_VARIABLE(g_variables.m_mv_edge_jump, bool) && VelocityKey(g_variables.m_mv_edge_jump_key))
			return;
		if (GET_VARIABLE(g_variables.m_mv_long_jump, bool) && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump, bool) && VelocityKey(g_variables.m_mv_long_jump_key))
			return;
		if (GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && GET_VARIABLE(g_variables.m_mv_mini_jump_edge_jump, bool) && VelocityKey(g_variables.m_mv_mini_jump_key))
			return;

		// long / mini jump's edge jump took this tick (EdgeJump runs first): no stop under it
		if (EdgeJumpCommand == pCommand->CommandNumber || LadderJumpCommand == pCommand->CommandNumber)
			return;

		if (!pre.OnGround)
			return;

		const Vector3D velocity = pre.Velocity;
		const float speed = Speed2D(velocity);
		const Vector3D origin = pre.Origin;
		const float standable = ConVarFloat("sv_standable_normal", 0.7f);

		const bool atEdge = CheckEdge(pre, 1, standable);

		bool approachingEdge = false;
		if (!atEdge && speed > 1.f)
		{
			const float friction = ConVarFloat("sv_friction", 5.2f);
			const float stopSpeed = ConVarFloat("sv_stopspeed", 80.f);
			const int ticksNeeded = (std::max)(2,static_cast<int>(std::ceilf(speed / (friction * pre.SurfaceFriction * std::fmaxf(speed, stopSpeed) * TICK_INTERVAL))));

			for (int i = 2; i <= ticksNeeded + 2; ++i)
			{
				if (CheckEdge(pre, i, standable))
				{
					approachingEdge = true;
					break;
				}
			}
		}

		if (!atEdge && !approachingEdge)
			return;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const float viewYaw = BaseYaw(pCommand, pre);
		const float viewYawRad = viewYaw * DEG_TO_RAD;
		const float maxWeaponSpeed = pre.MaxSpeed;

		const auto stopMove = [&](float& forward, float& left)
		{
			const float stopYaw = std::atan2f(velocity.y, velocity.x) * RAD_TO_DEG + 180.f;
			const float rotation = (viewYaw - stopYaw) * DEG_TO_RAD;

			const float accelSpeed = ConVarFloat("sv_accelerate", 5.5f) * maxWeaponSpeed * pre.SurfaceFriction * TICK_INTERVAL;
			const float moveSpeed = (speed < accelSpeed) ? speed : maxWeaponSpeed;
			const float fwd = std::clamp(moveSpeed / maxWeaponSpeed, 0.f, 1.f);

			forward = std::clamp(std::cosf(rotation) * fwd, -1.f, 1.f);
			left = std::clamp(std::sinf(rotation) * fwd * -1.f, -1.f, 1.f);
		};

		bool write = false;
		float forward = 0.f, left = 0.f;

		if (atEdge)
		{
			const float forwardMove = pBase->ForwardMove;
			const float leftMove = pBase->SideMove;

			const float wishX = std::cosf(viewYawRad) * forwardMove - std::sinf(viewYawRad) * leftMove;
			const float wishY = std::sinf(viewYawRad) * forwardMove + std::cosf(viewYawRad) * leftMove;
			const float wishLen = std::sqrtf(wishX * wishX + wishY * wishY);

			bool pushedBack = false;
			if (wishLen > 0.001f)
			{
				const float wishNormX = wishX / wishLen;
				const float wishNormY = wishY / wishLen;

				const float testX = origin.x + wishNormX * 4.f;
				const float testY = origin.y + wishNormY * 4.f;

				CGameTrace trace;
				const bool traced = Hull("velocity edge stop", Vector3D(testX, testY, origin.z + 2.f), Vector3D(testX, testY, origin.z - 4.f), pre.Mins, pre.Maxs, trace);
				const bool inputTowardEdge = traced && (trace.Fraction >= 1.f || trace.Normal.z < standable);

				if (inputTowardEdge)
				{
					const float pushbackYaw = std::atan2f(wishNormY, wishNormX) * RAD_TO_DEG + 180.f;
					const float pushbackRotation = (viewYaw - pushbackYaw) * DEG_TO_RAD;

					forward = std::clamp(std::cosf(pushbackRotation) * 0.3f, -1.f, 1.f);
					left = std::clamp(std::sinf(pushbackRotation) * -0.3f, -1.f, 1.f);
					write = true;
					pushedBack = speed <= 5.f;
				}
			}

			if (!pushedBack && speed > 1.f)
			{
				stopMove(forward, left);
				write = true;
			}
		}
		else
		{
			stopMove(forward, left);
			write = true;
		}

		if (!write)
			return;

		VelocityMove(pCommand, forward, left, true);
		const uint64_t keys = KeysFor(forward, left);
		DropRecorded(pCommand, MOVE_KEYS & ~keys, false);
		HoldRecorded(pCommand, keys, false);

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[velocity] edge stop: cmd %u %s, speed %.1f -> move %.2f/%.2f", pCommand->CommandNumber, atEdge ? "at the edge" : "edge ahead", speed, forward, left);
	}

	void FastLadder(CUserCmd* pCommand)
	{
		if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd || !GET_VARIABLE(g_variables.m_mv_fast_ladder, bool) || !VelocityKey(g_variables.m_mv_fast_ladder_key))
			return;
		// no ladder regrab took the keys out of this jump off the ladder
		if (NoRegrabCommand == pCommand->CommandNumber)
			return;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		if (!pPawn || !pPawn->IsEntityAlive())
			return;

		static const uint32_t moveTypeOffset = SchemaManager::GetOffset("C_BaseEntity", "m_nActualMoveType");
		if (!moveTypeOffset)
		{
			static bool reported = false;
			if (!reported)
			{
				reported = true;
				MESSAGE_ERROR("[velocity] fast ladder off: schema C_BaseEntity::m_nActualMoveType missing");
			}
			return;
		}

		const uint8_t moveType = *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(pPawn) + moveTypeOffset);
		if (moveType != MOVETYPE_LADDER_V)
			return;

		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const float forwardMove = pBase->ForwardMove;
		const float sideMove = pBase->SideMove;

		if (forwardMove == 0.f && sideMove == 0.f)
			return;

		Vector3D viewAngles = pBase->ViewAngles ? pBase->ViewAngles->Angle : Vector3D(0.f, 0.f, 0.f);
		if (Interfaces::pCSGOInput)
		{
			if (Vector3D* pViewAngles = Interfaces::pCSGOInput->GetViewAngles())
				viewAngles = *pViewAngles;
		}

		// decided on the cmd's first pass: a later pass may read our own -1 back
		static uint32_t latchCommand = 0;
		static bool goingUp = false;
		if (latchCommand != pCommand->CommandNumber)
		{
			latchCommand = pCommand->CommandNumber;
			goingUp = std::fabsf(forwardMove) > 0.01f ? forwardMove > 0.f : viewAngles.x < 0.f;
		}

		const Vector3D modified(89.f, NormalizeYaw(viewAngles.y + (goingUp ? -90.f : 90.f)), 0.f);

		VelocityMove(pCommand, -1.f, goingUp ? 1.f : -1.f, false);

		const uint64_t keys = IN_BACK | (goingUp ? IN_MOVELEFT : IN_MOVERIGHT);
		WriteHeld(pCommand, MOVE_KEYS & ~keys, false, false);
		WriteHeld(pCommand, keys, true, false);

		if (pBase->ViewAngles)
		{
			pBase->SetBits(BASE_BITS_VIEWANGLES);
			pBase->ViewAngles->Angle = modified;
		}

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[velocity] fast ladder: cmd %u %s, view yaw %.1f -> cmd angles %.1f/%.1f", pCommand->CommandNumber, goingUp ? "up" : "down", viewAngles.y, modified.x, modified.y);
	}
}
