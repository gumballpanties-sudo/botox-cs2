#include "solace_plan.h"
#include "../indicators/indicators.h"

using namespace SolacePort;

namespace
{
	constexpr uint32_t STEP_ANALOG = MOVESTEP_BITS_ANALOG_FORWARD_DELTA | MOVESTEP_BITS_ANALOG_LEFT_DELTA;

	CSubtickMoveStep* StepAt(CBaseUserCmdPB* pBase, int index)
	{
		auto& moves = pBase->SubtickMoves;
		if (!moves.pRep || index < 0 || index >= moves.nCurrentSize || index >= moves.pRep->nAllocatedSize)
			return nullptr;
		return moves.pRep->tElements[index];
	}

	// the contents of two steps, not their pointers: the save / restore around a trial goes by index
	void SwapSteps(CSubtickMoveStep* a, CSubtickMoveStep* b)
	{
		std::swap(a->CachedBits, b->CachedBits);
		std::swap(a->Buttons, b->Buttons);
		std::swap(a->Pressed, b->Pressed);
		std::swap(a->When, b->When);
		std::swap(a->AnalogForwardDelta, b->AnalogForwardDelta);
		std::swap(a->AnalogLeftDelta, b->AnalogLeftDelta);
		std::swap(a->AnalogPitchDelta, b->AnalogPitchDelta);
		std::swap(a->AnalogYawDelta, b->AnalogYawDelta);
	}

	// an empty step at `when` (solace 0x18070ca70 and the fields it writes)
	CSubtickMoveStep* NewStep(CUserCmd* pCommand, float when)
	{
		CSubtickMoveStep* pStep = AcquireSubtickStep(pCommand);
		if (!pStep)
			return nullptr;

		pStep->SetBits(MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED | MOVESTEP_BITS_WHEN);
		pStep->Buttons = 0;
		pStep->Pressed = false;
		pStep->When = when;
		return pStep;
	}

	void SetAnalog(CSubtickMoveStep* pStep, float forward, float left)
	{
		pStep->SetBits(STEP_ANALOG);
		pStep->AnalogForwardDelta = forward;
		pStep->AnalogLeftDelta = left;
	}

	// the cmd's view yaw, with its has bit (msg + 0x10, the y bit is 2)
	void SetViewYaw(CBaseUserCmdPB* pBase, float yaw)
	{
		*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(pBase->ViewAngles) + 0x10) |= 2;
		pBase->ViewAngles->Angle.y = yaw;
	}

	// solace 0x180512780: sv_subtick_movement_view_angles (on when the convar is not there)
	bool StepAnglesWork()
	{
		static CConVar* pConVar = nullptr;
		if (!pConVar && Interfaces::pConVar)
			pConVar = Interfaces::pConVar->GetConVar("sv_subtick_movement_view_angles");
		return pConVar ? pConVar->value.i1 : true;
	}

	// solace 0x180512d30: the yaw of the movement through the first step's yaw change, the cmd's own view yaw stays. False:
	// not possible in this cmd (the caller turns the view instead).
	bool ApplyStepYaw(CUserCmd* pCommand, float viewYaw, float yaw)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase || !pBase->ViewAngles || !Finite(viewYaw) || !Finite(yaw))
			return false;

		pBase->SetBits(BASE_BITS_VIEWANGLES);
		if (!StepAnglesWork())
			return false;

		const int count = StepCount(pCommand);
		CSubtickMoveStep* pFirst = StepAt(pBase, 0);
		if (count < 1 || !pFirst || pFirst->Buttons != 0 || !(pFirst->When <= 0.f))
			return false;

		// the change that gives exactly this yaw on top of the view's
		float delta = yaw - viewYaw;
		for (int i = 0; i < 8 && viewYaw + delta != yaw; ++i)
			delta = std::nextafterf(delta, viewYaw + delta < yaw ? FLT_MAX : -FLT_MAX);

		if (delta != 0.f)
		{
			// the tick ends with a step that changes nothing
			CSubtickMoveStep* pLast = count > 1 ? StepAt(pBase, count - 1) : nullptr;
			const bool usable = pLast && pLast->Buttons == 0 && pLast->When >= 1.f && pLast->AnalogForwardDelta == 0.f && pLast->AnalogLeftDelta == 0.f;
			if (!usable)
			{
				pLast = AcquireSubtickStep(pCommand);
				if (!pLast)
					return false;
			}

			pLast->Buttons = 0;
			pLast->Pressed = false;
			pLast->SetBits(MOVESTEP_BITS_BUTTON | MOVESTEP_BITS_PRESSED | MOVESTEP_BITS_WHEN);
			pLast->When = 1.f;
			SetAnalog(pLast, 0.f, 0.f);

			// a new step may have moved the list
			pFirst = StepAt(pBase, 0);
			if (!pFirst)
				return false;
		}

		for (int i = 0; i < StepCount(pCommand); ++i)
		{
			if (CSubtickMoveStep* pStep = StepAt(pBase, i))
			{
				pStep->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
				pStep->AnalogYawDelta = 0.f;
			}
		}

		SetViewYaw(pBase, viewYaw);
		pFirst->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
		pFirst->AnalogYawDelta = delta;
		return true;
	}
}

namespace SolacePort
{
	float WrapYaw(float yaw)
	{
		if (!Finite(yaw))
			return yaw;
		for (; yaw > 180.f; yaw -= 360.f) {}
		for (; yaw < -180.f; yaw += 360.f) {}
		return yaw;
	}

	MovePlan MakePlan(double x, double y, float refYaw, float magnitude)
	{
		MovePlan plan;
		if (!(magnitude > 0.f))
		{
			plan.Yaw = WrapYaw(refYaw);
			return plan;
		}

		constexpr double HALF_PI = 1.5707963267948966;
		const double direction = std::atan2(y, x);
		const double reference = static_cast<double>(refYaw) * 0.017453292519943295;
		const double right = std::cos((direction - HALF_PI) - reference);
		const double left = std::cos((direction + HALF_PI) - reference);

		const double degrees = (left <= right ? direction - HALF_PI : direction + HALF_PI) * 57.29577951308232;
		plan.Yaw = WrapYaw(static_cast<float>(degrees));
		plan.Left = right < left ? -magnitude : magnitude;
		return plan;
	}

	bool ReadAfter(C_CSPlayerPawn* pPawn, uintptr_t services, TrialResult& out)
	{
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		float origin[3];
		if (!RunCommandTrial::PredictedOrigin(pPawn, origin))
			return false;

		// looked up once: this runs after every trial
		static const uint32_t absVelocity = Field("C_BaseEntity", "m_vecAbsVelocity");
		static const uint32_t flags = Field("C_BaseEntity", "m_fFlags");
		static const uint32_t ducked = Field("CCSPlayer_MovementServices", "m_bDucked");
		static const uint32_t jumpTick = Field("CCSPlayer_MovementServices", "m_nLastJumpTick");

		out.Origin = Vector3D(origin[0], origin[1], origin[2]);
		out.Velocity = Read<Vector3D>(pawn, absVelocity, Vector3D(NAN, NAN, NAN));
		if (!Finite(out.Origin) || !Finite(out.Velocity))
			return false;

		out.Landed = (Read<uint32_t>(pawn, flags, 0) & FL_ONGROUND) != 0;
		out.Ducked = Read<bool>(services, ducked, false);
		out.JumpTick = Read<int>(services, jumpTick, 0);
		out.Remainder = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		return true;
	}

	float HullCentre(float z, bool ducked)
	{
		return (ducked ? 54.f : 72.f) * 0.5f + z;
	}

	bool StartSolid(const CGameTrace& trace)
	{
		return reinterpret_cast<const uint8_t*>(&trace)[0xbb] != 0;
	}

	bool ValidHit(const CGameTrace& trace)
	{
		return !StartSolid(trace) && Finite(trace.Fraction) && trace.Fraction >= 0.f && trace.Fraction < 1.f && Finite(trace.Normal);
	}

	float PositiveOr(float value, float fallback)
	{
		return (Finite(value) && value > 0.f) ? value : fallback;
	}

	void AirMove(uintptr_t services, double& wishSpeed, double& accel)
	{
		const float airWish = PositiveOr(ConVarFloat("sv_air_max_wishspeed", 30.f), 30.f);
		const float airAccelerate = ConVarFloat("sv_airaccelerate", 12.f);
		const double accelerate = (Finite(airAccelerate) && airAccelerate > 0.f) ? static_cast<double>(airAccelerate) * 0.5 : 6.0;
		const float maxSpeed = PositiveOr(Read<float>(services, Field("CPlayer_MovementServices", "m_flMaxspeed"), 250.f), 250.f);
		const float friction = PositiveOr(Read<float>(services, Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);

		wishSpeed = static_cast<double>((std::min)(airWish, maxSpeed));
		accel = accelerate * static_cast<double>(maxSpeed) * static_cast<double>(friction) * 0.015625;
	}

	void SnapAxis(float& x, float& y)
	{
		if (std::fabs(x) < 0.0001f)
		{
			x = 0.f;
			y = y >= 0.f ? 1.f : -1.f;
		}
		else if (std::fabs(y) < 0.0001f)
		{
			x = x >= 0.f ? 1.f : -1.f;
			y = 0.f;
		}
	}

	// 0x1804d4ee0
	void AirPlanner::WishAt(double angle, bool toward, double& x, double& y) const
	{
		const double c = std::cos(angle) * (toward ? -1.0 : 1.0);
		const double s = std::sin(angle);
		x = c * static_cast<double>(NormalX) + s * static_cast<double>(AlongX);
		y = c * static_cast<double>(NormalY) + s * static_cast<double>(AlongY);
	}

	// 0x1804d4a80: the speed across the wall one command gains with the wish turned by `angle` from the normal
	double AirPlanner::GainAt(double angle, bool toward) const
	{
		double x, y;
		WishAt(angle, toward, x, y);

		double add = WishSpeed - (static_cast<double>(Velocity.x) * x + static_cast<double>(Velocity.y) * y);
		add = (std::min)((std::max)(add, 0.0), Accel);
		return std::cos(angle) * add;
	}

	Vector3D AirPlanner::Accelerated(double x, double y) const
	{
		double add = WishSpeed - (static_cast<double>(Velocity.x) * x + static_cast<double>(Velocity.y) * y);
		add = (std::min)((std::max)(add, 0.0), Accel);
		return Vector3D(static_cast<float>(Velocity.x + x * add), static_cast<float>(Velocity.y + y * add), Velocity.z);
	}

	bool AirPlanner::For(double target, MovePlan& plan, Vector3D* pVelocity) const
	{
		const double wanted = std::fabs(target);
		if (wanted < 1e-5)
		{
			if (NothingForZero)
			{
				plan = MovePlan{};
				plan.Yaw = WrapYaw(RefYaw);
				if (pVelocity)
					*pVelocity = Velocity;
				return true;
			}

			plan = MakePlan(AlongX, AlongY, RefYaw, 1.f);
			if (pVelocity)
				*pVelocity = Accelerated(AlongX, AlongY);
			return true;
		}

		const bool toward = target > 0.0;
		if (GainAt(0.0, toward) < wanted)
			return false;

		constexpr double HALF_PI = 1.5707963267948966;
		if (GainAt(HALF_PI, toward) > wanted)
			return false;

		double low = 0.0;
		double high = HALF_PI;
		for (int i = 0; i < 48; ++i)
		{
			const double middle = 0.5 * (low + high);
			if (GainAt(middle, toward) > wanted)
				low = middle;
			else
				high = middle;
		}

		double x, y;
		WishAt(high, toward, x, y);
		plan = MakePlan(x, y, RefYaw, 1.f);
		if (pVelocity)
			*pVelocity = Accelerated(x, y);
		return true;
	}

	void DrawWorldLine(const Vector3D& from, const Vector3D& to, const Colors& color, float thickness)
	{
		Vector2D a, b;
		if (!Math::WorldToScreen(from, a) || !Math::WorldToScreen(to, b))
			return;

		RenderStackSystem::Line::Draw(a, b, Colors(0, 0, 0, 200), thickness + 2.f);
		RenderStackSystem::Line::Draw(a, b, color, thickness);
	}

	void DrawPlainLine(const Vector3D& from, const Vector3D& to, const Colors& color, float thickness)
	{
		Vector2D a, b;
		if (Math::WorldToScreen(from, a) && Math::WorldToScreen(to, b))
			RenderStackSystem::Line::Draw(a, b, color, thickness);
	}

	void DrawWorldArrow(const Vector3D& from, const Vector3D& direction, float length, const Colors& color)
	{
		const Vector3D tip(from.x + direction.x * length, from.y + direction.y * length, from.z + direction.z * length);
		DrawWorldLine(from, tip, color, 2.f);

		// to the side, level
		float sideX = 1.f, sideY = 0.f;
		const float flat = direction.x * direction.x + direction.y * direction.y;
		if (flat >= 0.0001f)
		{
			const float scale = 1.f / std::sqrt(flat);
			sideX = -direction.y * scale;
			sideY = direction.x * scale;
		}

		const Vector3D back(tip.x - direction.x * 6.f, tip.y - direction.y * 6.f, tip.z - direction.z * 6.f);
		DrawWorldLine(tip, Vector3D(back.x + sideX * 3.5f, back.y + sideY * 3.5f, back.z), color, 1.5f);
		DrawWorldLine(tip, Vector3D(back.x - sideX * 3.5f, back.y - sideY * 3.5f, back.z), color, 1.5f);
	}

	bool CommandSave::Save(CUserCmd* pCommand, float fallbackYaw)
	{
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return false;

		Value = pCommand->ButtonState.Value;
		Changed = pCommand->ButtonState.ValueChanged;
		Scroll = pCommand->ButtonState.ValueScroll;
		Forward = pBase->ForwardMove;
		Left = pBase->SideMove;
		Yaw = pBase->ViewAngles ? pBase->ViewAngles->Angle.y : fallbackYaw;

		Steps.clear();
		for (int i = 0; i < StepCount(pCommand); ++i)
		{
			if (CSubtickMoveStep* pStep = StepAt(pBase, i))
				Steps.push_back({ pStep->CachedBits, pStep->Buttons, pStep->Pressed, pStep->When, pStep->AnalogForwardDelta,
					pStep->AnalogLeftDelta, pStep->AnalogPitchDelta, pStep->AnalogYawDelta });
		}

		return true;
	}

	void CommandSave::Restore(CUserCmd* pCommand) const
	{
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return;

		pCommand->ButtonState.Value = Value;
		pCommand->ButtonState.ValueChanged = Changed;
		pCommand->ButtonState.ValueScroll = Scroll;

		pBase->SetBits(BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE);
		pBase->ForwardMove = Forward;
		pBase->SideMove = Left;

		if (pBase->ViewAngles)
		{
			pBase->SetBits(BASE_BITS_VIEWANGLES);
			SetViewYaw(pBase, Yaw);
		}

		// a write in between may have dropped steps (DropEmptySteps): the slots stay allocated, so the count comes back first
		const int count = static_cast<int>(Steps.size());
		auto& moves = pBase->SubtickMoves;
		if (moves.pRep && count > moves.nCurrentSize && count <= moves.pRep->nAllocatedSize)
			moves.nCurrentSize = count;
		for (int i = 0; i < count; ++i)
		{
			if (CSubtickMoveStep* pStep = StepAt(pBase, i))
			{
				const Step& step = Steps[i];
				pStep->CachedBits = step.Bits;
				pStep->Buttons = step.Buttons;
				pStep->Pressed = step.Pressed;
				pStep->When = step.When;
				pStep->AnalogForwardDelta = step.Forward;
				pStep->AnalogLeftDelta = step.Left;
				pStep->AnalogPitchDelta = step.Pitch;
				pStep->AnalogYawDelta = step.YawDelta;
			}
		}

		SetStepCount(pCommand, count);
		SyncButtons(pCommand);
	}

	void SyncButtons(CUserCmd* pCommand)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase || !pBase->ButtonState)
			return;

		pBase->SetBits(BASE_BITS_BUTTONS);
		CInButtonStatePb* pState = pBase->ButtonState;
		pState->SetBits(BUTTON_STATE_PB_BITS_BUTTONSTATE1 | BUTTON_STATE_PB_BITS_BUTTONSTATE2 | BUTTON_STATE_PB_BITS_BUTTONSTATE3);
		pState->ButtonPressed = pCommand->ButtonState.Value;
		pState->ButtonChanged = pCommand->ButtonState.ValueChanged;
		pState->ButtonScroll = pCommand->ButtonState.ValueScroll;
	}


	void ApplyMove(CUserCmd* pCommand, float startForward, float startLeft, float viewYaw, const MovePlan& plan, float cut, bool silent)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase)
			return;

		pCommand->CSGOUserCmd.SetBits(CSGOUSERCMD_BITS_BASE);
		pBase->SetBits(BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE);
		pBase->ForwardMove = plan.Forward;
		pBase->SideMove = plan.Left;

		const uint64_t before = pCommand->ButtonState.Value;
		uint64_t buttons = before & ~MOVE_KEYS;
		if (plan.Left > 0.f)
			buttons |= IN_MOVELEFT;
		else if (plan.Left < 0.f)
			buttons |= IN_MOVERIGHT;
		if (plan.Forward > 0.f)
			buttons |= IN_FORWARD;
		else if (plan.Forward < 0.f)
			buttons |= IN_BACK;

		pCommand->ButtonState.Value = buttons;
		pCommand->ButtonState.ValueChanged |= MOVE_KEYS & (buttons ^ before);
		pCommand->ButtonState.ValueScroll &= ~MOVE_KEYS;

		// no step of the cmd moves or turns, the first one at 0 without a key takes the move
		CSubtickMoveStep* pStart = nullptr;
		int startIndex = 0;
		const int count = StepCount(pCommand);
		for (int i = 0; i < count; ++i)
		{
			CSubtickMoveStep* pStep = StepAt(pBase, i);
			if (!pStep)
				continue;

			pStep->SetBits(MOVESTEP_BITS_BUTTON);
			pStep->Buttons &= ~MOVE_KEYS;
			SetAnalog(pStep, 0.f, 0.f);
			pStep->SetBits(MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA);
			pStep->AnalogPitchDelta = 0.f;
			pStep->AnalogYawDelta = 0.f;

			if (!pStart && pStep->Buttons == 0 && !(pStep->When > 0.f))
			{
				pStart = pStep;
				startIndex = i;
			}
		}

		if (!pStart)
		{
			pStart = NewStep(pCommand, 0.f);
			startIndex = StepCount(pCommand) - 1;
		}

		if (pStart)
		{
			SetAnalog(pStart, plan.Forward - startForward, plan.Left - startLeft);

			// first in the cmd
			for (int i = startIndex; i > 0; --i)
			{
				CSubtickMoveStep* pA = StepAt(pBase, i);
				CSubtickMoveStep* pB = StepAt(pBase, i - 1);
				if (!pA || !pB)
					break;
				SwapSteps(pA, pB);
			}

			if (cut > 0.f && cut < 1.f)
			{
				// written twice into the same cmd (the search, then the last pass over it): the step is already there
				bool there = false;
				for (int i = 1; i < StepCount(pCommand) && !there; ++i)
				{
					CSubtickMoveStep* pStep = StepAt(pBase, i);
					if (pStep && pStep->Buttons == 0 && pStep->When == cut)
					{
						SetAnalog(pStep, 0.f, plan.Left < 0.f ? -2e-6f : 2e-6f);
						there = true;
					}
				}

				if (!there)
				{
					if (CSubtickMoveStep* pCut = NewStep(pCommand, cut))
					{
						SetAnalog(pCut, 0.f, plan.Left < 0.f ? -2e-6f : 2e-6f);

						// in the order of the tick, after the first
						for (int i = StepCount(pCommand) - 1; i > 1; --i)
						{
							CSubtickMoveStep* pA = StepAt(pBase, i);
							CSubtickMoveStep* pB = StepAt(pBase, i - 1);
							if (!pA || !pB || pB->When <= cut)
								break;
							SwapSteps(pA, pB);
						}
					}
				}
			}
		}

		if (pBase->ViewAngles)
		{
			pBase->SetBits(BASE_BITS_VIEWANGLES);

			bool done = false;
			float yaw = plan.Yaw;
			if (silent)
			{
				if (plan.Left != 0.f || plan.Forward != 0.f)
					done = ApplyStepYaw(pCommand, viewYaw, plan.Yaw);
				else
					yaw = viewYaw;
			}

			if (!done)
				SetViewYaw(pBase, yaw);
		}

		// second piece turns. Piece moves with yaw of step it ENDS at (Mori physics.cpp BuildSteps), so turn on closing step at 1, not cut
		if (plan.CutTurn != 0.f && cut > 0.f && cut < 1.f && StepAnglesWork())
		{
			CSubtickMoveStep* pLast = StepAt(pBase, StepCount(pCommand) - 1);
			if (!pLast || pLast->Buttons != 0 || pLast->When < 1.f || pLast->AnalogForwardDelta != 0.f || pLast->AnalogLeftDelta != 0.f)
				pLast = NewStep(pCommand, 1.f);
			if (pLast)
			{
				SetAnalog(pLast, 0.f, 0.f);
				pLast->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
				pLast->AnalogYawDelta = plan.CutTurn;
			}
		}
	}

	bool ApplyPhases(CUserCmd* pCommand, float startYaw, const StrafePhases& phases)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase || !pBase->ViewAngles || phases.Count < 1 || !StepAnglesWork())
			return false;

		const float nudge = pBase->SideMove < 0.f ? -2e-6f : 2e-6f;
		const auto stepAt = [&](float when, bool closing) -> bool
			{
				for (int i = 1; i < StepCount(pCommand); ++i)
				{
					CSubtickMoveStep* pStep = StepAt(pBase, i);
					if (pStep && pStep->Buttons == 0 && (closing ? pStep->When >= 1.f : pStep->When == when))
						return true;
				}
				CSubtickMoveStep* pStep = NewStep(pCommand, when);
				if (!pStep)
					return false;
				SetAnalog(pStep, 0.f, closing ? 0.f : nudge);
				return true;
			};

		for (int i = 0; i < phases.Count; ++i)
		{
			if (phases.When[i] > 0.f && phases.When[i] < 1.f && !stepAt(phases.When[i], false))
				return false;
		}
		if (!stepAt(1.f, true))
			return false;

		// in the order of the tick, the start step stays first
		const int count = StepCount(pCommand);
		for (int i = 2; i < count; ++i)
		{
			for (int j = i; j > 1; --j)
			{
				CSubtickMoveStep* pA = StepAt(pBase, j);
				CSubtickMoveStep* pB = StepAt(pBase, j - 1);
				if (!pA || !pB || !(pB->When > pA->When))
					break;
				SwapSteps(pA, pB);
			}
		}

		// a piece moves at the yaw summed through the step that ENDS it (ref-subtick-yaw-ends-interval)
		float sum = startYaw;
		for (int i = 1; i < count; ++i)
		{
			CSubtickMoveStep* pStep = StepAt(pBase, i);
			if (!pStep)
				return false;
			float want = startYaw;
			for (int k = 0; k < phases.Count && phases.When[k] < pStep->When; ++k)
				want = phases.Yaw[k];
			const float delta = WrapYaw(want - sum);
			pStep->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
			pStep->AnalogYawDelta = delta;
			sum += delta;
		}
		return true;
	}

	void DropEmptySteps(CUserCmd* pCommand)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		if (!pBase || !pBase->SubtickMoves.pRep)
			return;

		const int count = StepCount(pCommand);
		int kept = 0;
		for (int i = 0; i < count; ++i)
		{
			CSubtickMoveStep* pStep = StepAt(pBase, i);
			if (!pStep)
				return;

			const bool empty = pStep->Buttons == 0 && pStep->When > 0.f && pStep->When < 1.f && pStep->AnalogForwardDelta == 0.f && pStep->AnalogLeftDelta == 0.f &&
				pStep->AnalogPitchDelta == 0.f && pStep->AnalogYawDelta == 0.f;
			if (empty)
				continue;

			// it moves to the front, the one it changes places with is spare from now on
			if (kept != i)
				std::swap(pBase->SubtickMoves.pRep->tElements[i], pBase->SubtickMoves.pRep->tElements[kept]);
			++kept;
		}

		SetStepCount(pCommand, kept);
	}

	void DescribeSteps(CUserCmd* pCommand, char* out, size_t size)
	{
		if (!size)
			return;
		out[0] = 0;
		CBaseUserCmdPB* pBase = pCommand ? pCommand->CSGOUserCmd.BaseUserCmd : nullptr;
		if (!pBase)
			return;

		size_t used = 0;
		const int count = StepCount(pCommand);
		for (int i = 0; i < count && used + 24 < size; ++i)
		{
			const CSubtickMoveStep* pStep = StepAt(pBase, i);
			if (!pStep)
				break;
			const bool moves = pStep->AnalogForwardDelta != 0.f || pStep->AnalogLeftDelta != 0.f;
			const bool turns = pStep->AnalogYawDelta != 0.f || pStep->AnalogPitchDelta != 0.f;
			const int written = snprintf(out + used, size - used, "%s%.5f%s%s%s", i ? " " : "", pStep->When, pStep->Buttons ? "b" : "", moves ? "m" : "", turns ? "t" : "");
			if (written <= 0)
				break;
			used += static_cast<size_t>(written);
		}
	}

	bool SeenFrom(const Vector3D& eye, const Vector3D& point, float slack)
	{
		CGameTrace trace{};
		TraceHull("seen", eye, point, Vector3D(-0.05f, -0.05f, -0.05f), Vector3D(0.05f, 0.05f, 0.05f), trace);
		if (StartSolid(trace) || !(trace.Fraction < 1.f))
			return true;

		const float x = point.x - eye.x, y = point.y - eye.y, z = point.z - eye.z;
		return std::sqrt(x * x + y * y + z * z) * (1.f - trace.Fraction) <= slack;
	}

	float ReachableYaw(float viewYaw, float yaw)
	{
		for (int i = 0; i < 4; ++i)
		{
			const float sum = viewYaw + (yaw - viewYaw);
			if (sum == yaw)
				break;
			yaw = sum;
		}
		return yaw;
	}

	void DetectionLine(int type, const char* event)
	{
		n_indicators::print_detection(type, event);
	}
}
