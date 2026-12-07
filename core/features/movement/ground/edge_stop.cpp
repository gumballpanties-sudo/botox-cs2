#include "ground_common.h"

namespace
{
	using MovementInternal::GroundCommon::Hull;
	using MovementInternal::GroundCommon::BaseYaw;

	// no standable ground under the hull ticks_ahead ticks along the velocity
	bool CheckEdge(const PreState& pre, int ticksAhead, float standable)
	{
		Vector3D predicted = pre.Origin;
		predicted.x += pre.Velocity.x * TICK_INTERVAL * static_cast<float>(ticksAhead);
		predicted.y += pre.Velocity.y * TICK_INTERVAL * static_cast<float>(ticksAhead);

		const Vector3D start(predicted.x, predicted.y, predicted.z + 2.f);
		const Vector3D end(predicted.x, predicted.y, predicted.z - 4.f);

		CGameTrace trace;
		if (!Hull("edge", start, end, pre.Mins, pre.Maxs, trace))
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
}

namespace MovementInternal
{
	void EdgeStop(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_edge_stop, bool) || !BindActive(g_variables.m_mv_edge_stop_key))
			return;

		if (GET_VARIABLE(g_variables.m_mv_edge_jump, bool) && BindActive(g_variables.m_mv_edge_jump_key))
			return;
		if (GET_VARIABLE(g_variables.m_mv_long_jump, bool) && GET_VARIABLE(g_variables.m_mv_long_jump_edge_jump, bool) && BindActive(g_variables.m_mv_long_jump_key))
			return;
		if (GET_VARIABLE(g_variables.m_mv_mini_jump, bool) && GET_VARIABLE(g_variables.m_mv_mini_jump_edge_jump, bool) && BindActive(g_variables.m_mv_mini_jump_key))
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
				const bool traced = Hull("edge stop", Vector3D(testX, testY, origin.z + 2.f), Vector3D(testX, testY, origin.z - 4.f), pre.Mins, pre.Maxs, trace);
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

		FeatureMove(pCommand, forward, left, true);
		const uint64_t keys = KeysFor(forward, left);
		DropRecorded(pCommand, MOVE_KEYS & ~keys, false);
		HoldRecorded(pCommand, keys, false);

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 500))
			MESSAGE_INFO("[ground] edge stop: cmd %u %s, speed %.1f -> move %.2f/%.2f", pCommand->CommandNumber, atEdge ? "at the edge" : "edge ahead", speed, forward, left);
	}
}
