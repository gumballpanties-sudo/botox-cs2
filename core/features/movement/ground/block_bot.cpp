#include "ground_common.h"
#include "block_math.h"
#include "../../../cache/cache.h"

#include <cfloat>
#include <chrono>
#include <cstring>

namespace
{
	using MovementInternal::GroundCommon::BaseYaw;
	using TrickCore::Field;
	using TrickCore::Read;

	constexpr float HEAD_RANGE = 100.f;
	// other players are drawn this far behind the last news of them, on top of the ping (tune: riding a head you trail = up)
	constexpr float DRAWN_BEHIND = 2.f * TICK_INTERVAL;
	// two players about as near: stay on the one you are on
	constexpr float STICK = 32.f;

	struct Target
	{
		C_CSPlayerPawn* Pawn = nullptr;
		Vector3D Origin, Velocity;
		float EyeZ = 64.f;
		float Dist = FLT_MAX;
	};

	// the one blocked last cmd, compared only, never read
	const C_CSPlayerPawn* Current = nullptr;
	uint32_t LastCommand = 0;
	BlockMath::Track Path;

	// csgo: nearest live player of any team
	bool Nearest(const Vector3D& from, Target& best)
	{
		float bestRank = FLT_MAX;
		C_CSPlayerPawn* local = Globals::LocalPlayerPawn;
		const uint32_t dormant = Field("CGameSceneNode", "m_bDormant");

		for (const auto& entry : Cache::GetEntitiesFromCache())
		{
			if (!entry.pBaseEntity)
				continue;
			const CSchemaClassBinding* binding = entry.pBaseEntity->GetSchemaClassBinding();
			if (!binding || !binding->szName || std::strcmp(binding->szName, "CCSPlayerController") != 0)
				continue;

			auto* ctrl = reinterpret_cast<CCSPlayerController*>(entry.pBaseEntity);
			if (ctrl == Globals::LocalPlayerController || !ctrl->GetPawnHandle().IsValid())
				continue;

			auto* pawn = reinterpret_cast<C_CSPlayerPawn*>(EntitySystem::GetEntityByHandle(ctrl->GetPawnHandle()));
			if (!pawn || pawn == local || pawn->GetHealth() <= 0)
				continue;

			CGameSceneNode* node = pawn->GetSceneNode();
			if (!node || Read<bool>(reinterpret_cast<uintptr_t>(node), dormant, false))
				continue;

			const Vector3D origin = node->GetAbsOrigin();
			const float dist = (origin - from).Length();
			const float rank = pawn == Current ? dist - STICK : dist;
			if (rank >= bestRank)
				continue;

			bestRank = rank;
			best.Pawn = pawn;
			best.Origin = origin;
			best.Velocity = pawn->GetAbsVelocity();
			const float eye = pawn->GetViewOffset().z;
			best.EyeZ = origin.z + (eye > 1.f ? eye : 64.f);
			best.Dist = dist;
		}

		return best.Pawn != nullptr;
	}
}

namespace MovementInternal
{
	uint32_t BlockBotCommand = 0;

	// Blockbot (botox csgo). On the target's head: match its velocity, pull to its centre. On the ground / in air beside it:
	// the same pull, to the spot right in front of where it is heading (BlockMath::Block).
	void BlockBot(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_blockbot, bool) || !BindActive(g_variables.m_mv_blockbot_key))
			return;

		if (RideOwnsTick(pCommand->CommandNumber) || MoveTypeNow() != MOVETYPE_WALK)
			return;

		// key let go since: a new pick, no old path
		if (pCommand->CommandNumber - LastCommand > 8)
			Current = nullptr;
		LastCommand = pCommand->CommandNumber;

		Target t;
		if (!Nearest(pre.Origin, t))
		{
			Current = nullptr;
			static ULONGLONG lastNone = 0;
			if (LogEvery(lastNone, 1000))
				MESSAGE_INFO("[ground] blockbot: cmd %u no live player around", pCommand->CommandNumber);
			return;
		}

		if (t.Pawn != Current)
		{
			Current = t.Pawn;
			Path.Reset();
		}
		Path.Add(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), { t.Origin.x, t.Origin.y });

		BlockMath::V2 velocity{ t.Velocity.x, t.Velocity.y };
		const bool measured = Path.Velocity(BlockMath::SPEED_WINDOW, velocity);
		BlockMath::V2 heading = velocity;
		Path.Velocity(BlockMath::HEADING_WINDOW, heading);

		// ponytail: scoreboard ping as the lead (csgo lerp + latency), same as grenade aim
		const int ping = Read<int>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController), Field("CCSPlayerController", "m_iPing"), 0);
		const float lead = std::clamp(static_cast<float>(ping), 0.f, 400.f) * 0.001f + DRAWN_BEHIND;

		const BlockMath::V2 me{ pre.Origin.x, pre.Origin.y };
		const BlockMath::V2 target{ t.Origin.x + velocity.x * lead, t.Origin.y + velocity.y * lead };

		// csgo: head bone under your feet and within 100 = you ride it
		const bool head = t.EyeZ < pre.Origin.z && t.Dist < HEAD_RANGE;
		const BlockMath::Goal goal = head ? BlockMath::Goal{ target, velocity } : BlockMath::Block(me, target, velocity, heading);

		const auto [forward, left] = BlockMath::Move(me, { pre.Velocity.x, pre.Velocity.y }, goal,
			BaseYaw(pCommand, pre) * DEG_TO_RAD, pre.MaxSpeed);

		FeatureMove(pCommand, forward, left, true);
		BlockBotCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[ground] blockbot: cmd %u %s dist %.1f spot %.1f off, target speed %.1f (%s, game says %.1f) own %.1f ping %d -> move %.2f/%.2f",
				pCommand->CommandNumber, head ? "head" : "path", t.Dist, std::hypot(goal.At.x - me.x, goal.At.y - me.y), std::hypot(velocity.x, velocity.y),
				measured ? "measured" : "game", Speed2D(t.Velocity), Speed2D(pre.Velocity), ping, forward, left);
	}
}
