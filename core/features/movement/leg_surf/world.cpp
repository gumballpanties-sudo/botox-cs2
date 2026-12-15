#include "leg_surf_internal.h"
#include "../shared/physics/native.h"

#include <chrono>

using namespace MovementInternal;

namespace
{
	// map meshes seen lately: a box the probes miss still gets their triangles
	struct KnownMesh
	{
		uintptr_t Mesh = 0;
		ULONGLONG Seen = 0;
	};

	KnownMesh Known[8];

	struct Probed
	{
		uint32_t Serial = 0;
		Vector3D Centre, Half;
		bool NonMesh = false;
	};
	Probed ProbeMemo[8];
	uint32_t ProbeSerial = 1, ProbeNext = 0;   // the serial moves on every cmd (BuildWorld)

	void Remember(uintptr_t mesh, ULONGLONG now)
	{
		KnownMesh* pSlot = &Known[0];
		for (KnownMesh& k : Known)
		{
			if (k.Mesh == mesh)
			{
				k.Seen = now;
				return;
			}
			if (k.Seen < pSlot->Seen)
				pSlot = &k;
		}
		pSlot->Mesh = mesh;
		pSlot->Seen = now;
	}
}

namespace LegSurf
{
	bool BuildWorld(uintptr_t pawn, uintptr_t services, World& out)
	{
		out = World{};
		++ProbeSerial;
		if (!pawn)
			return false;

		AirModel::Build(pawn, services, out.Rules);
		out.HullHalf = out.Rules.Maxs.x;
		if (Globals::LocalPlayerController)
			ReadGameTimes(services, TrickCore::Read<int>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController), TrickCore::Field("CBasePlayerController", "m_nTickBase"), 0), out.Times);
		out.AccelMult = TrickCore::PositiveOr(TrickCore::Read<float>(services, TrickCore::Field("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction"), 1.f), 1.f);

		std::array<movement::shared::physics::Coder_t, 3> coders{};
		if (movement::shared::velocity_encoding(reinterpret_cast<void*>(pawn), coders) && coders[0].valid && coders[1].valid && coders[2].valid)
		{
			out.Quantize = true;
			for (int i = 0; i < 3; ++i)
			{
				out.QLow[i] = coders[i].low;
				out.QHigh[i] = coders[i].high;
				out.QScale[i] = coders[i].scale;
				out.QInv[i] = coders[i].inv;
				out.QBits[i] = coders[i].bits;
				out.QFlags[i] = coders[i].flags;
			}
		}
		else
		{
			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 5000))
				MESSAGE_INFO("[leg surf] no velocity encoders: sims run without the network quantize");
		}

		return TrickCore::Finite(out.Rules.Mins) && TrickCore::Finite(out.Rules.Maxs);
	}

	void ReadGameTimes(uintptr_t services, int tick, GameTimes& out)
	{
		using TrickCore::Field;
		using TrickCore::Read;
		out = GameTimes{};
		const uint32_t modern = Field("CCSPlayer_MovementServices", "m_ModernJump");
		const uint32_t landTick = Field("CCSPlayerModernJump", "m_nLastLandedTick"), landFrac = Field("CCSPlayerModernJump", "m_flLastLandedFrac");
		const uint32_t landVz = Field("CCSPlayerModernJump", "m_flLastLandedVelocityZ");
		if (!services || !modern || !landTick || !landFrac || !landVz)
			return;
		out.Modern = !ConVarBool("sv_legacy_jump");

		const uintptr_t jump = services + modern;
		out.LandTick = Read<int>(jump, landTick, 0);
		out.LandFrac = Read<float>(jump, landFrac, 0.f);
		out.LandVz = Read<float>(jump, landVz, 0.f);
		out.Window = ConVarFloat("sv_bhop_time_window", TICK);
		out.JumpTick = Read<int>(services, Field("CCSPlayer_MovementServices", "m_nLastJumpTick"), 0);
		out.JumpFrac = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flLastJumpFrac"), 0.f);
		out.JumpVz = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flLastJumpVelocityZ"), 0.f);
		out.StashWhen = Read<float>(services, Field("CCSPlayer_MovementServices", "m_fStashGrenadeParameterWhen"), 0.f);
		if (Read<bool>(services, Field("CCSPlayer_MovementServices", "m_bUseFrictionStashedSpeed"), false))
			out.FrictionFrac = Read<float>(services, Field("CCSPlayer_MovementServices", "m_flUseFrictionStashedSpeedUntilFrac"), 0.f);
		out.LiveTick = MovementInternal::MoveTick(tick);
		out.Shift = out.LiveTick - tick;
		out.Valid = std::isfinite(out.LandFrac) && std::isfinite(out.LandVz) && std::isfinite(out.Window) && std::isfinite(out.JumpFrac) && std::isfinite(out.JumpVz) &&
			std::isfinite(out.StashWhen) && std::isfinite(out.FrictionFrac);
	}

	bool BodyFromPre(const PreState& pre, int tick, Body& out)
	{
		out = Body{};
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(Globals::LocalPlayerPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;

		out.P.Origin = pre.Origin;
		out.P.Velocity = pre.Velocity;
		out.P.Remainder = TrickCore::Read<float>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		if (!TrickCore::Finite(out.P.Remainder))
			out.P.Remainder = 0.f;
		out.P.Friction = TrickCore::PositiveOr(pre.SurfaceFriction, 1.f);
		out.P.Ducked = TrickCore::Read<bool>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_bDucked"), false);
		out.P.ApexPending = TrickCore::Read<bool>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_bJumpApexPending"), false);
		out.P.OnGround = pre.OnGround;

		out.Ok = services && TrickCore::Finite(pre.Origin) && TrickCore::Finite(pre.Velocity);
		out.Walk = MoveTypeNow() == MovementInternal::MOVETYPE_WALK;
		out.Tick = tick;
		out.Held = pre.Buttons;
		out.ViewYaw = pre.BaseYaw;

		// the analog the last cmd left, only on an axis whose key it held
		const MoveOffsets& o = GetMoveOffsets();
		if ((pre.Flags & 0x60) == 0)
		{
			const float forward = ReadField<float>(services, o.CmdForward, 0.f);
			const float left = ReadField<float>(services, o.CmdLeft, 0.f);
			if ((pre.HeldBefore & (IN_FORWARD | IN_BACK)) && std::isfinite(forward) && std::fabs(forward) < 10.f)
				out.FwdNow = forward;
			if ((pre.HeldBefore & (IN_MOVELEFT | IN_MOVERIGHT)) && std::isfinite(left) && std::fabs(left) < 10.f)
				out.LeftNow = left;
		}

		return out.Ok;
	}

	bool TraceHull(const World&, const Vector3D& from, const Vector3D& to, const Vector3D& mins, const Vector3D& maxs, CGameTrace& tr)
	{
		return TrickCore::TraceHull("leg surf", from, to, mins, maxs, tr);
	}

	bool QueryNear = false;
	double QueryMs = 0.0;
	int Queries = 0;

	bool QueryTris(const World& w, const Vector3D& lo, const Vector3D& hi, std::vector<std::array<Vector3D, 3>>& tris, bool& nonMesh)
	{
		struct Clock
		{
			std::chrono::steady_clock::time_point At = std::chrono::steady_clock::now();
			~Clock() { QueryMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - At).count(); ++Queries; }
		} clock;
		tris.clear();
		nonMesh = false;
		if (!TrickCore::Finite(lo) || !TrickCore::Finite(hi) || hi.x < lo.x || hi.y < lo.y || hi.z < lo.z)
			return false;

		const Vector3D centre((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
		const Vector3D half((hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f);
		const Vector3D probeMaxs(half.x * 0.5f, half.y * 0.5f, half.z * 0.5f);
		const Vector3D probeMins(-probeMaxs.x, -probeMaxs.y, -probeMaxs.z);
		const ULONGLONG now = GetTickCount64();

		// the probes only find the meshes: a look ahead asks tick after tick along one wall, a box probed this cmd next to this one will do
		constexpr float NEAR_BOX = 12.f;
		const Probed* same = nullptr;
		for (const Probed& q : ProbeMemo)
			if (QueryNear && q.Serial == ProbeSerial && std::fabs(q.Centre.x - centre.x) <= NEAR_BOX && std::fabs(q.Centre.y - centre.y) <= NEAR_BOX && std::fabs(q.Centre.z - centre.z) <= NEAR_BOX &&
				std::fabs(q.Half.x - half.x) < 4.f && std::fabs(q.Half.z - half.z) < 12.f)
				same = &q;
		if (same)
			nonMesh = same->NonMesh;
		else
		{
			constexpr float D = 0.70710678f;
			static const float DIRS[10][3] = { { 1.f, 0.f, 0.f }, { -1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, -1.f, 0.f }, { D, D, 0.f }, { D, -D, 0.f },
				{ -D, D, 0.f }, { -D, -D, 0.f }, { 0.f, 0.f, -1.f }, { 0.f, 0.f, 1.f } };

			for (const float* d : DIRS)
			{
				const float reach = half.x * 0.5f * std::fabs(d[0]) + half.y * 0.5f * std::fabs(d[1]) + half.z * 0.5f * std::fabs(d[2]) + 1.f;
				const Vector3D end(centre.x + d[0] * reach, centre.y + d[1] * reach, centre.z + d[2] * reach);
				CGameTrace tr{};
				if (!TraceHull(w, centre, end, probeMins, probeMaxs, tr))
					break;
				if (!TrickCore::StartSolid(tr) && !(tr.Fraction < 1.f))
					continue;

				// unsure: a moved / scaled mesh (prop) counts as a shape without readable triangles
				const uintptr_t mesh = PhysicsMesh::MeshOf(tr);
				if (mesh)
					Remember(mesh, now);
				else
					nonMesh = true;
			}

			// the original queries the whole box; the probes above leave its rim out (a wall 16+ u out at the feet of a tall box):
			// the full-width box swept down and up over the query covers all of it
			const Vector3D slabMaxs(half.x, half.y, half.z * 0.5f), slabMins(-half.x, -half.y, -half.z * 0.5f);
			const Vector3D top(centre.x, centre.y, centre.z + half.z * 0.5f), bottom(centre.x, centre.y, centre.z - half.z * 0.5f);
			for (int k = 0; k < 2; ++k)
			{
				CGameTrace tr{};
				if (!TraceHull(w, k ? bottom : top, k ? top : bottom, slabMins, slabMaxs, tr))
					break;
				if (!TrickCore::StartSolid(tr) && !(tr.Fraction < 1.f))
					continue;
				const uintptr_t mesh = PhysicsMesh::MeshOf(tr);
				if (mesh)
					Remember(mesh, now);
				else
					nonMesh = true;
			}
			ProbeMemo[ProbeNext++ % 8] = { ProbeSerial, centre, half, nonMesh };
		}

		for (KnownMesh& k : Known)
		{
			if (!k.Mesh)
				continue;
			if (now - k.Seen > 10000)
			{
				k = KnownMesh{};
				continue;
			}

			const bool readable = PhysicsMesh::ForTriangles(k.Mesh, lo, hi, [&](int, const Vector3D c[3]) -> bool
				{
					const float minX = (std::min)({ c[0].x, c[1].x, c[2].x }), maxX = (std::max)({ c[0].x, c[1].x, c[2].x });
					const float minY = (std::min)({ c[0].y, c[1].y, c[2].y }), maxY = (std::max)({ c[0].y, c[1].y, c[2].y });
					const float minZ = (std::min)({ c[0].z, c[1].z, c[2].z }), maxZ = (std::max)({ c[0].z, c[1].z, c[2].z });
					if (minX <= hi.x && maxX >= lo.x && minY <= hi.y && maxY >= lo.y && minZ <= hi.z && maxZ >= lo.z)
						tris.push_back({ c[0], c[1], c[2] });
					return true;
				});
			if (!readable)
				k = KnownMesh{};
		}

		return true;
	}

	float Norm180(float yaw)
	{
		if (std::fabs(yaw) > 180.f)
			yaw += -360.f * std::floor(yaw * (1.f / 360.f) + 0.5f);
		return (std::min)((std::max)(yaw, -180.f), 180.f);
	}
}
