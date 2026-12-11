#include "air_probe.h"
#include "run_command_trial.h"
#include "prediction.h"

#include "../features.h"
#include "../../menu/menu_deps.h"
#include "../../../valve/interfaces/global_vars.h"

#include <cmath>
#include <cstring>

namespace
{
	// the game's move data (client.dll 0x1808e5b30, its air move)
	constexpr uint32_t MOVE_YAW = 0x18;          // view angles at +0x14
	constexpr uint32_t MOVE_FORWARD = 0x2c;
	constexpr uint32_t MOVE_SIDE = 0x30;
	constexpr uint32_t MOVE_VELOCITY = 0x38;
	constexpr uint32_t MOVE_TOUCHED = 0x98;      // the touched entities: the count, the array at +0xa0
	constexpr uint32_t MOVE_TOUCHED_END = 0xb0;
	constexpr uint32_t MOVE_ORIGIN = 0xc8;
	constexpr uint32_t MOVE_SIZE = 0x138;

	AirProbe::HandlerFn Handler = nullptr;
	void* HandlerContext = nullptr;
	bool Called = false;
	bool InHandler = false;
	int Skip = 0;

	uint32_t RemainderOffset()
	{
		static const uint32_t offset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
		return offset;
	}

	// the jump's apex flag, and the two fields of the surf sounds after it
	uint32_t ApexOffset()
	{
		static const uint32_t offset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_bJumpApexPending");
		return offset;
	}

	CConVar* SurfSounds()
	{
		static CConVar* pConVar = nullptr;
		if (!pConVar && Interfaces::pConVar)
			pConVar = Interfaces::pConVar->GetConVar("sv_surf_sounds");
		return pConVar;
	}

	float& FloatAt(uint8_t* base, uint32_t offset)
	{
		return *reinterpret_cast<float*>(base + offset);
	}
}

namespace AirProbe
{
	Call::Call(void* pServices, uint8_t* pMove)
		: Services(static_cast<uint8_t*>(pServices)), Move(pMove)
	{
		memcpy(SavedMove, Move, MOVE_SIZE);
		SideSpeed = std::fabs(FloatAt(Move, MOVE_SIDE));

		if (RemainderOffset())
			SavedRemainder = FloatAt(Services, RemainderOffset());
		if (ApexOffset())
			memcpy(SavedApex, Services + ApexOffset(), sizeof(SavedApex));

		// the move plays the surf sounds
		if (CConVar* pSounds = SurfSounds())
		{
			Sounds = pSounds->value.i1;
			pSounds->value.i1 = false;
		}
	}

	Call::~Call()
	{
		if (CConVar* pSounds = SurfSounds())
			pSounds->value.i1 = Sounds;
	}

	const float* Call::Origin() const
	{
		return reinterpret_cast<const float*>(SavedMove + MOVE_ORIGIN);
	}

	const float* Call::Velocity() const
	{
		return reinterpret_cast<const float*>(SavedMove + MOVE_VELOCITY);
	}

	float Call::Yaw() const
	{
		return *reinterpret_cast<const float*>(SavedMove + MOVE_YAW);
	}

	float Call::Side() const
	{
		return *reinterpret_cast<const float*>(SavedMove + MOVE_SIDE);
	}

	float Call::Forward() const
	{
		return *reinterpret_cast<const float*>(SavedMove + MOVE_FORWARD);
	}

	float Call::Remainder() const
	{
		return SavedRemainder;
	}

	float Call::FrameTime() const
	{
		const uint8_t* base = GlobalVars::Base();
		return base ? *reinterpret_cast<const float*>(base + 0x34) : 0.f;
	}

	void Call::Restore()
	{
		// all but the touched entities' array: it may have grown
		memcpy(Move, SavedMove, MOVE_TOUCHED + 8);
		memcpy(Move + MOVE_TOUCHED_END, SavedMove + MOVE_TOUCHED_END, MOVE_SIZE - MOVE_TOUCHED_END);

		if (RemainderOffset())
			FloatAt(Services, RemainderOffset()) = SavedRemainder;
		if (ApexOffset())
			memcpy(Services + ApexOffset(), SavedApex, sizeof(SavedApex));
	}

	void Call::Run(float yaw, float left, Result& out)
	{
		FloatAt(Move, MOVE_YAW) = yaw;
		FloatAt(Move, MOVE_SIDE) = left > 0.f ? SideSpeed : left < 0.f ? -SideSpeed : 0.f;

		oAirMove(Services, Move);

		for (int i = 0; i < 3; ++i)
		{
			out.Origin[i] = FloatAt(Move, MOVE_ORIGIN + i * 4);
			out.Velocity[i] = FloatAt(Move, MOVE_VELOCITY + i * 4);
		}
		out.Remainder = RemainderOffset() ? FloatAt(Services, RemainderOffset()) : 0.f;

		Restore();
	}

	void Call::RunFrom(const float origin[3], const float velocity[3], float remainder, float yaw, float left, Result& out)
	{
		for (int i = 0; i < 3; ++i)
		{
			FloatAt(Move, MOVE_ORIGIN + i * 4) = origin[i];
			FloatAt(Move, MOVE_VELOCITY + i * 4) = velocity[i];
		}
		if (RemainderOffset())
			FloatAt(Services, RemainderOffset()) = remainder;
		Run(yaw, left, out);
	}

	void Call::Choose(float yaw, float left)
	{
		FloatAt(Move, MOVE_YAW) = yaw;
		FloatAt(Move, MOVE_SIDE) = left > 0.f ? SideSpeed : left < 0.f ? -SideSpeed : 0.f;
	}

	bool Ready()
	{
		return oAirMove != nullptr && RemainderOffset() && ApexOffset();
	}

	void Arm(HandlerFn handler, void* pContext, int airMove)
	{
		Handler = handler;
		HandlerContext = pContext;
		Called = false;
		Skip = airMove;
	}

	bool Disarm()
	{
		Handler = nullptr;
		HandlerContext = nullptr;
		InHandler = false;
		return Called;
	}

	void __fastcall hkAirMove(void* pServices, uint8_t* pMove)
	{
		if (g_ctx.m_unloading)
			return oAirMove(pServices, pMove);

		Prediction::TickCompareAirMove(pServices, pMove, false);
		if (Handler && !Called && !InHandler && RunCommandTrial::Running() && RunCommandTrial::CommandIndex() == 1 && Skip-- == 0)
		{
			Called = true;
			InHandler = true;
			{
				Call call(pServices, pMove);
				Handler(call, HandlerContext);
			}
			InHandler = false;
		}

		oAirMove(pServices, pMove);
		Prediction::TickCompareAirMove(pServices, pMove, true);
	}
}
