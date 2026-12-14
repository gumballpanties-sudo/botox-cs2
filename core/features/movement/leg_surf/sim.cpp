#include "leg_surf_internal.h"
#include "../shared/physics/physics.h"

namespace LegSurf
{
	int Pieces(const Plan& p, float end[16], float yaw[16], bool fwd[16])
	{
		int out = 0;
		float t = 0.f;
		const auto add = [&](float until, float y, bool f)
			{
				until = (std::min)(until, 1.f);
				if (!(until > t))
					return;
				end[out] = until;
				yaw[out] = y;
				fwd[out] = f;
				++out;
				t = until;
			};

		if (p.Count > 0)
		{
			const int count = (std::min)(p.Count, 16);
			for (int i = 0; i < count; ++i)
				add(i == count - 1 ? 1.f : p.Cut[i] * TICK, p.Yaw[i], p.Fwd[i] != 0);
		}
		else if (p.Type == 2)
		{
			add(p.N * TICK, p.Yaw0, p.Fwd0);
			add(1.f, p.Yaw1, p.Fwd1);
		}
		else
			add(1.f, p.Yaw0, p.Fwd0);

		return out;
	}

	Vector3D NetVelocity(const World& w, Vector3D v)
	{
		if (!w.Quantize)
			return v;
		float* axes[3] = { &v.x, &v.y, &v.z };
		for (int i = 0; i < 3; ++i)
		{
			movement::shared::physics::Coder_t coder;
			coder.low = w.QLow[i];
			coder.high = w.QHigh[i];
			coder.scale = w.QScale[i];
			coder.inv = w.QInv[i];
			coder.bits = w.QBits[i];
			coder.flags = w.QFlags[i];
			coder.valid = 1;
			*axes[i] = movement::shared::physics::Quantize(&coder, *axes[i]);
		}
		return v;
	}

	TickRec SimPlan(const World& w, const Body& start, const Plan& p, Body* end, std::vector<Vector3D>* pieces)
	{
		TickRec rec;
		if (pieces)
			pieces->clear();

		AirModel::Player pl = start.P;
		const bool duck = (start.Held & IN_DUCK) != 0 || start.P.Ducked;
		float ends[16], yaws[16];
		bool fwds[16];
		const int count = Pieces(p, ends, yaws, fwds);
		const bool fwdFinal = count > 0 && fwds[count - 1];

		if (start.Ok && start.Walk && !pl.OnGround)
		{
			AirModel::Rules rules = w.Rules;
			if (pl.Ducked)
				rules.MaxSpeed = DUCK_WISH * rules.MaxSpeed;
			float t = 0.f;
			for (int i = 0; i < count && !pl.OnGround; ++i)
			{
				const float radians = yaws[i] * 0.017453292f;
				AirModel::Tick(rules, pl, std::cos(radians), std::sin(radians), fwds[i] ? 1.f : 0.f, (ends[i] - t) * TICK);
				t = ends[i];
				if (pieces)
					pieces->push_back(pl.Origin);
			}

			pl.Velocity = NetVelocity(w, pl.Velocity);
		}

		rec.Ok = start.Ok && TrickCore::Finite(pl.Origin) && TrickCore::Finite(pl.Velocity);
		rec.Ended = pl.OnGround || !start.Walk;
		rec.Origin = pl.Origin;
		rec.Vx = pl.Velocity.x;
		rec.Vy = pl.Velocity.y;
		// unsure: the game's airborne vz post-step is not decoded, the model's vz already has both gravity halves
		rec.Vz = pl.Velocity.z;
		rec.Aux = pl.Remainder;

		if (end)
		{
			*end = start;
			end->P = pl;
			end->Ok = rec.Ok;
			end->Tick = start.Tick + 1;
			end->Held = (start.Held & ~static_cast<uint64_t>(IN_JUMP | IN_DUCK | IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT)) |
				(duck ? IN_DUCK : 0) | (fwdFinal ? IN_FORWARD : 0);
			end->FwdNow = fwdFinal ? 1.f : 0.f;
			end->LeftNow = 0.f;
		}

		return rec;
	}

	namespace
	{
		float MaxSlope(const Sit& s, const TickRec& r)
		{
			const float u = -(s.Ny * r.Vx) + r.Vy * s.Nx;
			float best = 0.f;
			const auto over = [&](const Line* lines, int count)
				{
					for (int i = 0; i < count; ++i)
					{
						const float run = lines[i].THi - lines[i].TLo;
						if (0.f < run)
						{
							const float slope = u * (-(lines[i].ZHi - lines[i].ZLo) / run);
							best = std::isnan(best) ? slope : (slope > best ? slope : best);
						}
					}
				};
			over(s.Head, (std::min)(s.HeadCount, 8));
			over(s.Leg, (std::min)(s.LegCount, 8));
			return best < 19.f ? best : 19.f;
		}
	}

	bool LegAccept(const Sit& s, const TickRec& r)
	{
		if (!r.Ok || r.Ended || !(r.Vz - s.Vz0 > 3.f))
			return false;
		return -9.5f - MaxSlope(s, r) < r.Vz;
	}

	bool RiseAccept(const Sit& s, const TickRec& r)
	{
		return r.Ok && !r.Ended && r.Vz <= RISE_VZ && s.Vz0 - r.Vz > 3.f;
	}

	bool IsHold(const Sit& s, const TickRec& r)
	{
		const AirModel::Player& S = s.S->P;
		const bool groundOnly = !s.MeshPlane && s.GroundFound;
		if (groundOnly)
		{
			if (1.f / 128.f <= std::fabs(r.Origin.z - S.Origin.z))
				return false;
		}
		else if (!(r.Origin.z == S.Origin.z))
			return false;

		const float gap = s.Gap + s.Nx * (r.Origin.x - S.Origin.x) + (r.Origin.y - S.Origin.y) * s.Ny;
		if (!groundOnly)
		{
			if (!(std::fabs(gap - s.Gap) <= s.TolF))
				return false;
		}
		else
		{
			if (!(gap <= 0.012f))
				return false;
			if (2.f <= std::fabs(r.Vx * s.Nx + s.Ny * r.Vy))
				return false;
			if (r.Origin.z < s.GroundZ)
				return false;
		}

		return std::hypot(S.Velocity.x, S.Velocity.y) + -0.03125f <= std::hypot(r.Vx, r.Vy);
	}
}
