#include "ground_common.h"

namespace
{
	using MovementInternal::GroundCommon::BaseYaw;

	// decided on the cmd's first pass
	bool DecideQuickStop(CUserCmd* pCommand, CounterLatch& out)
	{
		if (!GET_VARIABLE(g_variables.m_mv_quick_stop, bool))
			return false;

		// Pre is this cmd's (Run built it), edge stop did not take the move
		if (!Record.Valid || Record.Command != pCommand->CommandNumber || Record.MoveSet)
			return false;

		const PreState& pre = Pre;
		// "on land": the tick the hull lands in (this tick's landing only) counts as a ground tick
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
				MESSAGE_INFO("[ground] quick stop: cmd %u %s speed %.1f -> counter %.2f/%.2f", command, Pre.OnGround ? "ground" : "landing", Quick.Speed, Quick.Forward, Quick.Left);
		}

		if (!Quick.Active)
			return;

		// CS2 moves you from the subtick analog impulses, not the base fields: a step at the start of the tick sets the impulse
		FeatureMove(pCommand, Quick.Forward, Quick.Left, false);
	}
}
