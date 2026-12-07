#include "ground_common.h"
#include "../../../cache/cache.h"

#include <cfloat>
#include <cstring>

namespace
{
	using MovementInternal::GroundCommon::BaseYaw;
	using TrickCore::Field;
	using TrickCore::Read;

	// hull 32 wide: centres this far apart touch on the axis, diagonal still blocks
	constexpr float BLOCK_GAP = 36.f;
	// csgo: 10/s pull toward the spot
	constexpr float PULL_GAIN = 10.f;
	constexpr float HEAD_RANGE = 100.f;

	struct Target
	{
		C_CSPlayerPawn* Pawn = nullptr;
		Vector3D Origin, Velocity;
		float EyeZ = 64.f;
		float Dist = FLT_MAX;
	};

	// csgo: nearest live player of any team, picked again every cmd
	bool Nearest(const Vector3D& from, Target& best)
	{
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
			if (dist >= best.Dist)
				continue;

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

	// Blockbot (botox csgo). On the target's head: match its velocity, pull to its centre led by ping. On the ground / in air
	// beside it: the same pull, aimed one hull in front of where it is heading (stationary target: its side facing you).
	void BlockBot(CUserCmd* pCommand, const PreState& pre)
	{
		if (!GET_VARIABLE(g_variables.m_mv_blockbot, bool) || !BindActive(g_variables.m_mv_blockbot_key))
			return;

		if (RideOwnsTick(pCommand->CommandNumber) || MoveTypeNow() != MOVETYPE_WALK)
			return;

		Target t;
		if (!Nearest(pre.Origin, t))
			return;

		// ponytail: scoreboard ping as the lead (csgo lerp + latency), same as grenade aim
		const int ping = Read<int>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController), Field("CCSPlayerController", "m_iPing"), 0);
		const float lead = std::clamp(static_cast<float>(ping), 0.f, 400.f) * 0.001f;

		Vector3D point(t.Origin.x + t.Velocity.x * lead, t.Origin.y + t.Velocity.y * lead, 0.f);

		// csgo: head bone under your feet and within 100 = you ride it
		const bool head = t.EyeZ < pre.Origin.z && t.Dist < HEAD_RANGE;
		if (!head)
		{
			const float speed = Speed2D(t.Velocity);
			float dx = speed > 20.f ? t.Velocity.x / speed : pre.Origin.x - point.x;
			float dy = speed > 20.f ? t.Velocity.y / speed : pre.Origin.y - point.y;
			const float len = std::sqrtf(dx * dx + dy * dy);
			if (len > 0.001f)
			{
				point.x += dx / len * BLOCK_GAP;
				point.y += dy / len * BLOCK_GAP;
			}
		}

		// csgo: wish = 2 * want - own velocity
		const float wantX = t.Velocity.x + (point.x - pre.Origin.x) * PULL_GAIN;
		const float wantY = t.Velocity.y + (point.y - pre.Origin.y) * PULL_GAIN;
		const float wishX = wantX * 2.f - pre.Velocity.x;
		const float wishY = wantY * 2.f - pre.Velocity.y;

		const float yaw = BaseYaw(pCommand, pre) * DEG_TO_RAD;
		const float scale = 1.f / std::fmaxf(pre.MaxSpeed, 1.f);
		const float forward = std::clamp((std::cosf(yaw) * wishX + std::sinf(yaw) * wishY) * scale, -1.f, 1.f);
		const float left = std::clamp((-std::sinf(yaw) * wishX + std::cosf(yaw) * wishY) * scale, -1.f, 1.f);

		FeatureMove(pCommand, forward, left, true);
		BlockBotCommand = pCommand->CommandNumber;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[ground] blockbot: cmd %u %s dist %.1f target speed %.1f own %.1f ping %d -> move %.2f/%.2f", pCommand->CommandNumber,
				head ? "head" : "path", t.Dist, Speed2D(t.Velocity), Speed2D(pre.Velocity), ping, forward, left);
	}
}
