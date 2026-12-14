// Auto bounce (botox csgo hacks\movement\auto_bounce.cpp, modes drop in / keep speed / stop): a fall onto a slope turns the
// fall into speed. Flights run on the air model (the game's air move, clip and ground check); the cmd's own tick runs
// through the game's movement (TrialTick). Called after the rides (they own their cmds), before the jumps / strafes.
#include "../ground/ground_common.h"
#include "../shared/air_model.h"

#include <mutex>

namespace
{
	using namespace MovementInternal;
	using MovementInternal::GroundCommon::BaseYaw;

	constexpr float k_air_veer_cap = 30.f;
	constexpr float k_face_group_z = 8.f;
	constexpr float k_arrive_frac = 0.5f;
	constexpr float k_walkable_nz = 0.7f;
	constexpr int k_arm_window = 16;
	constexpr float k_clip_vz_eps = 1.f;
	constexpr int k_settle_cmds = 4;
	constexpr float k_chord_time = 0.0625f;
	constexpr float k_sweep_time = 1.f;
	constexpr float k_plan_hyst = 10.f;
	constexpr float k_same_face = 0.99f; // normal dot: a re-swept KEEP must meet the face it was solved on
	constexpr float k_budget_share = 0.25f;
	constexpr float k_fly_slack = 0.25f;
	constexpr float k_fly_max = 2.f;
	constexpr int k_coast_ticks = 4; // coasting high over the target: this many ticks free + one hull sweep
	constexpr float k_scan_radius = 24.f;
	constexpr int k_scan_rays = 8;
	constexpr float k_scan_inner_radius = 10.f;
	constexpr int k_scan_inner_rays = 6;
	constexpr float k_scan_depth = 1024.f;
	constexpr float k_support_offsets[] = { 3.f, 1.5f, 0.f, -1.5f, -3.f, -6.f, -9.f };
	constexpr int k_support_coarse[] = { 0, 2, 4, 5, 6 }; // the 3u-spaced slots the robust rule judges
	constexpr int k_refine_steps = 6;
	constexpr float k_refine_dz = 1.f;
	constexpr int k_refine_under = 6;
	constexpr int k_refine_wide = 8;
	constexpr float k_duck_lift = 9.f; // air duck: feet up 9 at once
	constexpr float k_duck_hull_z = 54.f;
	constexpr float k_stand_hull_z = 72.f;
	constexpr float k_duck_margin = 2.f;
	constexpr int k_align_slides = 4;
	constexpr float k_wall_nz = 0.1f;
	constexpr float k_lookahead_time = 2.f;
	constexpr float k_lookahead_step = 0.03125f;
	constexpr float k_lookahead_gap = 8.f;
	constexpr int k_scan_faces = 4;
	constexpr float k_fine_above = 24.f;
	constexpr float k_drop_min_pay = 100.f;
	constexpr int k_wide_flights = 6;
	constexpr float k_wide_rings[] = { 36.f, 54.f, 72.f };
	constexpr int k_wide_ring_rays[] = { 16, 20, 24 };
	constexpr int k_wide_max = 16 + 20 + 24;
	// brake curve at this share of the air authority: real authority 25% under the model still stops ON the spot
	constexpr float k_brake_margin = 0.75f;
	constexpr long long k_fly_reserve_us = 1000ll;
	constexpr float k_aim_span = 8.f;
	constexpr int k_aim_steps = 6;
	constexpr float k_side_max = 20.f; // deg off the fall line the bounce may throw you
	constexpr int k_refuse_release = 3;
	constexpr float k_exit_time = 0.0625f;
	constexpr float k_exit_min = 4.f;
	constexpr float k_snap_reach = 2.25f;
	constexpr float k_phase_shifts[] = { 1.5f, -1.5f, 3.f, -3.f, 4.5f, -4.5f, 6.f, -6.f };
	constexpr float k_min_face_nz = 0.99f;
	constexpr float k_creep = 2.f; // u/s left over a standable spot // ~8 deg: flatter = floor, not a bounce
	constexpr int k_viz_max = 300;
	constexpr float k_dt = TrickCore::TICK_F;
	constexpr uint32_t k_fl_onground = 1, k_fl_ducking = 2;

	float Dot(const Vector3D& a, const Vector3D& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	float Len2D(const Vector3D& v) { return std::sqrt(v.x * v.x + v.y * v.y); }
	Vector3D Cross(const Vector3D& a, const Vector3D& b) { return Vector3D(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
	Vector3D Unit(const Vector3D& v)
	{
		const float l = v.Length();
		return l > 0.f ? v / l : Vector3D(0.f, 0.f, 0.f);
	}

	// this cmd's world: the air model's rules, align on, the planning hull (ducked when the crouch plans)
	AirModel::Rules W;
	AirModel::Rules WT;          // W with the wish crop of a ducked brake (x0.34): the flights' ticks and the steer's key share
	int g_duck = -1;              // this cmd's duck: -1 untouched, 0 let go, 1 held (decided once, written once)
	bool g_ab_align = false;
	Vector3D g_mins, g_maxs;

	struct Budget
	{
		long long freq = 1, start = 0, span = 0;

		static long long Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// share of a tick, capped by what is left of the cmd's 0.3 tick shared clock (1 ms floor)
		void Start(float share)
		{
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			freq = f.QuadPart;
			start = Now();
			const double tick_us = 15625.0;
			const double since = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - CmdClockStart).count();
			const double us = std::clamp((std::min)(share * tick_us, 0.3 * tick_us - since), 1000.0, share * tick_us);
			span = static_cast<long long>(us * static_cast<double>(freq) / 1e6);
		}
		long long used_us() const { return (Now() - start) * 1000000ll / freq; }
		long long left_us() const { return (std::max)(0ll, span - (Now() - start)) * 1000000ll / freq; }
		bool expired() const { return Now() - start >= span; }
		bool cannot_fit(long long want_us) const { return (Now() - start) + want_us * freq / 1000000ll >= span; }
	};

	struct Tr
	{
		bool solid = true;
		float frac = 0.f;
		Vector3D end, normal;
		bool hit() const { return frac < 1.f; }
	};

	// a refused trace reads as start solid (never as a clear sweep)
	Tr Sweep(const Vector3D& a, const Vector3D& b, const Vector3D& mins, const Vector3D& maxs)
	{
		CGameTrace t{};
		Tr r;
		r.end = a;
		if (!TrickCore::TraceHull("auto bounce", a, b, mins, maxs, t))
			return r;
		r.solid = TrickCore::StartSolid(t);
		r.frac = std::clamp(t.Fraction, 0.f, 1.f);
		r.normal = t.Normal;
		r.end = a + (b - a) * r.frac;
		return r;
	}

	Tr Ray(const Vector3D& a, const Vector3D& b)
	{
		return Sweep(a, b, Vector3D(0.f, 0.f, 0.f), Vector3D(0.f, 0.f, 0.f));
	}

	float ab_max_speed() { return W.MaxSpeed > 1.f ? (std::min)(W.MaxSpeed, 450.f) : 250.f; }

	float ab_keep_speed(const float result, const float nz)
	{
		return nz >= k_walkable_nz && !ConVarBool("sv_enablebunnyhopping") ? (std::min)(result, ab_max_speed() * 1.1f) : result;
	}

	// the air model's acceleration a tick at full key (the brake's authority)
	float ab_accel_speed() { return WT.AirAccelerate * WT.MaxSpeed * k_dt; }

	// the air model's surface friction (vz at the tick's start, in the air)
	float ab_friction(const float vz) { return vz > 0.f && vz <= 140.f ? 0.25f : 1.f; }

	// the key share whose acceleration changes the velocity by `need` (1 at most)
	float ab_strength(const float need, const float vz_start)
	{
		const float per = WT.MaxSpeed * WT.AirAccelerate * ab_friction(vz_start) * k_dt;
		return per > 0.0001f ? (std::min)(need / per, 1.f) : 1.f;
	}

	float ab_stop_speed(const float dist, const float vz_start)
	{
		const auto travel = [&](const float w) {
			float v = w, vz = vz_start, d = w * k_dt;
			for (int k = 0; k < 256 && v > 0.f; ++k)
			{
				vz -= W.Gravity * k_dt;
				v = (std::max)(v - k_brake_margin * ab_accel_speed() * ab_friction(vz), 0.f);
				d += v * k_dt;
			}
			return d;
		};

		float lo = 0.f, hi = 450.f;
		if (travel(hi) <= dist)
			return hi;
		for (int i = 0; i < 12; ++i)
		{
			const float mid = (lo + hi) * 0.5f;
			(travel(mid) <= dist ? lo : hi) = mid;
		}
		return lo;
	}

	float ab_time_to_contact(const float vz, const float drop)
	{
		const float g = W.Gravity;
		return g > 1.f ? (std::max)((vz + std::sqrt(vz * vz + 2.f * g * drop)) / g, 0.f) : 0.f;
	}

	// crouch: brake unducked, duck once the unducked feet are within 2 ticks of fall over the contact. origin_z = ducked frame
	bool ab_duck_due(const float origin_z, const float vz, const float target_z)
	{
		const float t = 2.f * k_dt;
		const float fall = -vz * t + 0.5f * W.Gravity * t * t;
		return origin_z - k_duck_lift - target_z <= fall + k_duck_margin;
	}

	float ab_clip_xy(const Vector3D& v, const Vector3D& n)
	{
		const float into = Dot(v, n);
		if (into >= 0.f)
			return -1.f;
		return Len2D(Vector3D(v.x - n.x * into, v.y - n.y * into, 0.f));
	}

	float ab_bounce(const Vector3D& xy, const float vz_hit, const Vector3D& n)
	{
		return ab_keep_speed(ab_clip_xy(Vector3D(xy.x, xy.y, -vz_hit), n), n.z);
	}

	// angle between the bounce's exit xy and straight downhill
	float ab_side_deg(const Vector3D& out, const Vector3D& n)
	{
		const float flat = std::sqrt(n.x * n.x + n.y * n.y);
		const float spd = Len2D(out);
		if (flat < 0.01f || spd < 1.f)
			return 0.f;
		return std::acos(std::clamp((out.x * n.x + out.y * n.y) / (flat * spd), -1.f, 1.f)) * RAD_TO_DEG;
	}

	// a wall / crease right past the contact eats the slide: fraction of the exit run the hull gets (1 = clear)
	float ab_exit_room(const Vector3D& at, const Vector3D& out)
	{
		const float spd = Len2D(out);
		if (spd < 1.f)
			return 1.f;

		const float len = (std::max)(spd * k_exit_time, k_exit_min);
		const Vector3D from(at.x, at.y, at.z + 0.125f);
		const Tr tr = Sweep(from, Vector3D(from.x + out.x / spd * len, from.y + out.y / spd * len, from.z), g_mins, g_maxs);
		if (tr.solid)
			return 0.f;
		return tr.hit() && tr.normal.z < k_walkable_nz ? tr.frac : 1.f;
	}

	Vector3D ab_keep_velocity(const Vector3D& velocity, const Vector3D& n)
	{
		Vector3D keep(velocity.x, velocity.y, 0.f);
		const float flat = std::sqrt(n.x * n.x + n.y * n.y);
		if (flat < 0.001f)
			return keep;

		const float out = (velocity.x * n.x + velocity.y * n.y) / flat;
		if (out < 0.f)
		{
			keep.x -= n.x / flat * out;
			keep.y -= n.y / flat * out;
		}
		return keep;
	}

	struct ab_hit_t
	{
		Vector3D m_pos, m_normal;
		float m_angle = 0.f;
		float m_shape = 0.f;
	};

	struct ab_contact_t
	{
		Vector3D m_pos, m_normal;
		float m_time = 0.f;
	};

	struct ab_state_t
	{
		Vector3D origin, velocity;
	};

	struct ab_plan_t
	{
		bool m_valid = false;
		bool m_keep = false;
		Vector3D m_target, m_normal;
		float m_drop = 0.f;
		float m_vz_hit = 0.f;
		float m_ttc = 0.f;
		float m_result = 0.f;
		float m_floor = 0.f;
		int m_lookahead = 0;
		float m_place = 99.f;
		bool m_flown = false;
		float m_pred = -1.f;
		int m_pred_ticks = -1;
		bool m_first_ok = false;
		ab_state_t m_first;
		int m_slides = 0;
		float m_aim = 0.f;
		float m_side = -1.f;
		float m_room = -1.f;
	};

	ab_hit_t ab_make_hit(const Tr& tr)
	{
		const float nz = std::clamp(tr.normal.z, -1.f, 1.f);
		ab_hit_t h;
		h.m_pos = tr.end;
		h.m_normal = tr.normal;
		h.m_angle = std::acos(nz) * RAD_TO_DEG;
		h.m_shape = nz * std::sqrt((std::max)(1.f - nz * nz, 0.f));
		return h;
	}

	// down ray: z of what it lands on (miss = bottom), flat = may straddle a lip with a neighbour
	struct ab_ray_t
	{
		Vector3D start;
		float z = 0.f;
		bool flat = false;
	};

	ab_ray_t ab_ray_down(const Vector3D& start, const float depth, Tr& tr)
	{
		tr = Ray(start, Vector3D(start.x, start.y, start.z - depth));

		ab_ray_t r{ start, start.z - depth, true };
		if (tr.solid || tr.frac <= 0.f)
		{
			r.z = start.z;
			r.flat = false;
		}
		else if (tr.hit())
		{
			r.z = tr.end.z;
			r.flat = tr.normal.z >= 0.99f;
		}
		return r;
	}

	// ledge lip: two flat neighbours at different heights straddle an edge. halve toward it, a bevel answers sloped
	bool ab_refine(ab_ray_t a, ab_ray_t b, const float depth, ab_hit_t& out)
	{
		for (int i = 0; i < k_refine_steps; ++i)
		{
			Tr tr;
			const ab_ray_t m = ab_ray_down((a.start + b.start) * 0.5f, depth, tr);
			if (!tr.solid && tr.frac > 0.f && tr.hit() && tr.normal.z > 0.f && tr.normal.z < 0.99f)
			{
				out = ab_make_hit(tr);
				return true;
			}
			(std::fabs(m.z - a.z) < std::fabs(m.z - b.z) ? a : b) = m;
		}
		return false;
	}

	bool ab_lip(const ab_ray_t& a, const ab_ray_t& b)
	{
		return a.flat && b.flat && std::fabs(a.z - b.z) > k_refine_dz;
	}

	bool ab_same_plane(const ab_hit_t& a, const ab_hit_t& b)
	{
		return Dot(a.m_normal, b.m_normal) >= k_same_face && std::fabs(Dot(a.m_pos - b.m_pos, b.m_normal)) < 1.f;
	}

	// out = best face of the top group (what a straight fall meets). faces = the other slopes the rays saw: the ring is 8u wider
	// than the hull, so a ledge / wall trim beside you is "top" and used to hide the slope far under you
	bool ab_scan_below(const Vector3D& at, const float radius, const int rays, const float depth, ab_hit_t& out, Vector3D* patch_avg = nullptr,
		const Budget* budget = nullptr, ab_hit_t* faces = nullptr, int* n_faces = nullptr)
	{
		constexpr float two_pi = 6.28318530717958647692f;
		constexpr int k_max_rays = 64;

		ab_hit_t hits[k_max_rays + k_refine_under];
		ab_ray_t starts[k_max_rays];
		int count = 0;
		float top_z = -1e9f;

		const int ring = std::clamp(rays, 1, k_max_rays - 1 - k_scan_inner_rays);
		const int total = 1 + k_scan_inner_rays + ring;
		for (int i = 0; i < total; ++i)
		{
			Vector3D start = at;
			start.z += 2.f;
			if (i > 0)
			{
				const bool inner = i <= k_scan_inner_rays;
				const int n = inner ? k_scan_inner_rays : ring;
				const int j = inner ? i - 1 : i - 1 - k_scan_inner_rays;
				const float r = inner ? k_scan_inner_radius : radius;
				const float ang = static_cast<float>(j) / static_cast<float>(n) * two_pi;
				start.x += std::cos(ang) * r;
				start.y += std::sin(ang) * r;
			}

			Tr tr;
			starts[i] = ab_ray_down(start, depth, tr);

			if (tr.solid || !tr.hit() || tr.frac <= 0.f || tr.normal.z <= 0.f)
				continue;

			hits[count++] = ab_make_hit(tr);
			top_z = (std::max)(top_z, tr.end.z);
		}

		// centre-inner pairs first (a lip right under the hull), then each ring's neighbours
		int n_ref = 0;
		const auto pair = [&](const int i, const int j) {
			if (n_ref >= k_refine_under || !ab_lip(starts[i], starts[j]) || (budget && budget->expired()))
				return;
			++n_ref;
			if (ab_refine(starts[i], starts[j], depth, hits[count]))
			{
				top_z = (std::max)(top_z, hits[count].m_pos.z);
				++count;
			}
		};
		for (int j = 0; j < k_scan_inner_rays; ++j)
			pair(0, 1 + j);
		for (int j = 0; j < k_scan_inner_rays; ++j)
			pair(1 + j, 1 + (j + 1) % k_scan_inner_rays);
		for (int j = 0; j < ring; ++j)
			pair(1 + k_scan_inner_rays + j, 1 + k_scan_inner_rays + (j + 1) % ring);

		if (count <= 0)
			return false;

		int best = -1;
		for (int i = 0; i < count; ++i)
		{
			if (hits[i].m_pos.z >= top_z - k_face_group_z && (best < 0 || hits[i].m_shape > hits[best].m_shape))
				best = i;
		}
		if (best < 0)
			return false;

		out = hits[best];

		if (patch_avg)
		{
			Vector3D sum(0.f, 0.f, 0.f);
			int sum_count = 0;
			for (int i = 0; i < count; ++i)
			{
				if (hits[i].m_pos.z >= top_z - k_face_group_z && Dot(hits[i].m_normal, out.m_normal) >= k_same_face)
				{
					sum = sum + hits[i].m_pos;
					++sum_count;
				}
			}
			*patch_avg = sum / static_cast<float>(sum_count);
		}

		if (faces)
		{
			*n_faces = 0;
			for (int i = 0; i < count && *n_faces < k_scan_faces; ++i)
			{
				if (hits[i].m_normal.z > k_min_face_nz || ab_same_plane(hits[i], out))
					continue;
				bool dup = false;
				for (int j = 0; j < *n_faces && !dup; ++j)
					dup = ab_same_plane(hits[i], faces[j]);
				if (!dup)
					faces[(*n_faces)++] = hits[i];
			}
		}

		return true;
	}

	bool ab_hull_down(const Vector3D& from, const float depth, ab_contact_t& out)
	{
		const Tr tr = Sweep(from, Vector3D(from.x, from.y, from.z - depth), g_mins, g_maxs);
		if (tr.solid || tr.frac <= 0.f || !tr.hit() || tr.normal.z <= 0.f)
			return false;

		out.m_pos = tr.end;
		out.m_normal = tr.normal;
		return true;
	}

	bool ab_sweep_fall(const Vector3D& origin, const Vector3D& xy, const float vz, const float depth, const Budget& budget, ab_contact_t& out)
	{
		const float g = W.Gravity;
		Vector3D prev = origin;
		for (float t = k_chord_time; t < k_sweep_time + 0.001f; t += k_chord_time)
		{
			if (budget.expired())
				return false;

			const Vector3D p(origin.x + xy.x * t, origin.y + xy.y * t, origin.z + vz * t - 0.5f * g * t * t);
			const Tr tr = Sweep(prev, p, g_mins, g_maxs);
			if (tr.solid)
				return false;
			if (tr.hit())
			{
				if (tr.frac <= 0.f || tr.normal.z <= 0.f)
					return false;

				out.m_pos = tr.end;
				out.m_normal = tr.normal;
				out.m_time = t - k_chord_time * (1.f - tr.frac);
				return true;
			}
			if (origin.z - p.z > depth)
				return false;

			prev = p;
		}
		return false;
	}

	// align: a landing spot the hull can't fit at (wall in reach) slides flush along the wall it hits flying there level
	bool ab_flush_to_wall(const Vector3D& origin, const Vector3D& patch, Vector3D& out)
	{
		const Vector3D to(patch.x, patch.y, origin.z);
		const Tr tr = Sweep(origin, to, g_mins, g_maxs);
		if (tr.solid || !tr.hit() || std::fabs(tr.normal.z) >= k_wall_nz)
			return false;

		const Vector3D& n = tr.normal;
		const Vector3D left(to.x - tr.end.x, to.y - tr.end.y, 0.f);
		const float into = left.x * n.x + left.y * n.y;
		const Vector3D start(tr.end.x + n.x * 0.03125f, tr.end.y + n.y * 0.03125f, tr.end.z);
		const Tr slide = Sweep(start, Vector3D(start.x + left.x - n.x * into, start.y + left.y - n.y * into, start.z), g_mins, g_maxs);
		if (slide.solid)
			return false;

		out = slide.end;
		return true;
	}

	bool ab_plan_stop_at(const Vector3D& origin, const Vector3D& velocity, const Vector3D& patch, const float probe, const float need,
		const float max_ttc, ab_plan_t& out)
	{
		ab_contact_t c;
		Vector3D flush;
		if (!ab_hull_down(Vector3D(patch.x, patch.y, origin.z), probe, c) &&
			!(g_ab_align && ab_flush_to_wall(origin, patch, flush) && ab_hull_down(flush, probe + (origin.z - flush.z), c)))
			return false;

		out.m_keep = false;
		out.m_target = c.m_pos;
		out.m_normal = c.m_normal;
		out.m_drop = (std::max)(origin.z - c.m_pos.z, 0.f);
		out.m_vz_hit = std::sqrt(velocity.z * velocity.z + 2.f * W.Gravity * out.m_drop);
		out.m_ttc = ab_time_to_contact(velocity.z, out.m_drop);
		out.m_floor = ab_bounce(Vector3D(0.f, 0.f, 0.f), out.m_vz_hit, c.m_normal);
		out.m_result = out.m_floor; // stop over the patch, straight fall: the face pays from vz alone

		const Vector3D to(c.m_pos.x - origin.x, c.m_pos.y - origin.y, 0.f);
		const float dist = Len2D(to);
		const float toward = dist > 1.f ? (std::max)((velocity.x * to.x + velocity.y * to.y) / dist, 0.f) : 0.f;
		const bool reachable = dist <= (toward + k_air_veer_cap) * out.m_ttc + 1.f;

		out.m_valid = out.m_result >= need && out.m_ttc <= max_ttc && reachable;
		return out.m_valid;
	}

	float ab_ray_score(const Vector3D& origin, const Vector3D& velocity, const ab_hit_t& hit)
	{
		const float ray_drop = (std::max)(origin.z - hit.m_pos.z, 0.f);
		const float vz_hit = std::sqrt(velocity.z * velocity.z + 2.f * W.Gravity * ray_drop);
		return ab_bounce(Vector3D(0.f, 0.f, 0.f), vz_hit, hit.m_normal);
	}

	bool ab_plan_stop(const Vector3D& origin, const Vector3D& velocity, const ab_hit_t& hit, const Vector3D& patch, const float need,
		const float max_ttc, ab_plan_t& out)
	{
		out.m_result = ab_ray_score(origin, velocity, hit);
		if (out.m_result < need)
			return false;

		const float ray_drop = (std::max)(origin.z - hit.m_pos.z, 0.f);
		const float flat = std::sqrt(hit.m_normal.x * hit.m_normal.x + hit.m_normal.y * hit.m_normal.y);

		if (flat >= 0.01f)
		{
			constexpr int n = static_cast<int>(sizeof(k_support_offsets) / sizeof(k_support_offsets[0]));

			const Vector3D up(-hit.m_normal.x / flat, -hit.m_normal.y / flat, 0.f);
			const float support = g_maxs.x * std::fabs(up.x) + g_maxs.y * std::fabs(up.y);
			const float probe = ray_drop + 64.f + (support - k_support_offsets[n - 1]) * flat / (std::max)(hit.m_normal.z, 0.1f);

			const auto plan_at = [&](const float k, ab_plan_t& p) {
				const float back = support - k;
				const Vector3D at(hit.m_pos.x - up.x * back, hit.m_pos.y - up.y * back, hit.m_pos.z);
				ab_plan_stop_at(origin, velocity, at, probe, need, max_ttc, p);
				p.m_place = k;
				return Dot(p.m_normal, hit.m_normal) >= k_same_face;
			};

			ab_plan_t plans[n];
			bool on_face[n];
			for (int i = 0; i < n; ++i)
				on_face[i] = plan_at(k_support_offsets[i], plans[i]);

			// lowest 3u slot whose neighbours land on the face too (room for a stop error)
			constexpr int nc = static_cast<int>(sizeof(k_support_coarse) / sizeof(k_support_coarse[0]));
			for (int j = nc - 2; j >= 1; --j)
			{
				const int i = k_support_coarse[j];
				if (plans[i].m_valid && on_face[k_support_coarse[j - 1]] && on_face[k_support_coarse[j + 1]])
				{
					out = plans[i];
					return true;
				}
			}

			// thin face (ledge lip): middle of the widest valid run, its lowest slot if the middle misses
			int lo = -1, hi = -1;
			for (int i = 0; i < n;)
			{
				if (!plans[i].m_valid)
				{
					++i;
					continue;
				}
				int j = i;
				while (j + 1 < n && plans[j + 1].m_valid)
					++j;
				if (lo < 0 || j - i > hi - lo)
				{
					lo = i;
					hi = j;
				}
				i = j + 1;
			}
			if (lo >= 0)
			{
				ab_plan_t mid;
				out = hi > lo && plan_at((k_support_offsets[lo] + k_support_offsets[hi]) * 0.5f, mid) && mid.m_valid ? mid : plans[hi];
				return true;
			}
		}

		return ab_plan_stop_at(origin, velocity, patch, ray_drop + 64.f, need, max_ttc, out);
	}

	// drop in: rings beside us, each ray hit its own patch. hull must fly there level (no patch through a wall).
	// best analytic first, best FLOWN wins (one flight per face)
	template <class A>
	bool ab_plan_wide(const Vector3D& origin, const Vector3D& velocity, const float need, const float reach, const Budget& budget,
		const long long& reserve, A&& accept, ab_plan_t& out)
	{
		constexpr float two_pi = 6.28318530717958647692f;
		constexpr int k_rings = static_cast<int>(sizeof(k_wide_rings) / sizeof(k_wide_rings[0]));

		struct ray_cand_t
		{
			ab_hit_t hit;
			float score;
		};
		ray_cand_t cands[k_wide_max + k_refine_wide];
		int count = 0, n_ref = 0;

		const auto offer = [&](const ab_hit_t& hit) {
			const float score = ab_ray_score(origin, velocity, hit);
			if (score >= need)
				cands[count++] = { hit, score };
		};

		for (int ri = 0; ri < k_rings && k_wide_rings[ri] <= reach; ++ri)
		{
			const float r = k_wide_rings[ri];
			const int rays = k_wide_ring_rays[ri];
			ab_ray_t ring[24];
			int cast = 0;
			for (; cast < rays && !budget.cannot_fit(reserve); ++cast)
			{
				const float ang = (static_cast<float>(cast) + (ri & 1 ? 0.5f : 0.f)) / static_cast<float>(rays) * two_pi;
				const Vector3D start(origin.x + std::cos(ang) * r, origin.y + std::sin(ang) * r, origin.z + 2.f);

				Tr tr;
				ring[cast] = ab_ray_down(start, k_scan_depth, tr);

				const float nz = tr.normal.z;
				if (tr.solid || !tr.hit() || tr.frac <= 0.f || nz <= 0.f || nz >= 0.99f)
					continue;

				offer(ab_make_hit(tr));
			}

			for (int j = 0; j < rays && n_ref < k_refine_wide && cast == rays && !budget.cannot_fit(reserve); ++j)
			{
				const int k = (j + 1) % rays;
				if (!ab_lip(ring[j], ring[k]))
					continue;
				++n_ref;
				ab_hit_t hit;
				if (ab_refine(ring[j], ring[k], k_scan_depth, hit))
					offer(hit);
			}
		}

		std::sort(cands, cands + count, [](const ray_cand_t& a, const ray_cand_t& b) { return a.score > b.score; });

		ab_hit_t won;
		int flights = 0;
		for (int i = 0; i < count && flights < k_wide_flights && !budget.cannot_fit(reserve); ++i)
		{
			// more rays on the face that already flew = the same plan again
			if (out.m_valid && ab_same_plane(cands[i].hit, won))
				continue;

			ab_plan_t cand;
			if (!ab_plan_stop(origin, velocity, cands[i].hit, cands[i].hit.m_pos, need, 1e9f, cand) ||
				(out.m_valid && cand.m_result + k_plan_hyst <= out.m_pred))
				continue;

			const Tr wall = Sweep(origin, Vector3D(cand.m_target.x, cand.m_target.y, origin.z), g_mins, g_maxs);
			const bool slide_ok = g_ab_align && !wall.solid && std::fabs(wall.normal.z) < k_wall_nz;
			if (wall.solid || (wall.hit() && !slide_ok) || (++flights, !accept(cand)))
				continue;

			if (!out.m_valid || cand.m_pred > out.m_pred)
			{
				out = cand;
				out.m_lookahead = -1;
				won = cands[i].hit;
			}
		}
		return out.m_valid;
	}

	// keep: sweep current xy, strip the into-face part, re-sweep (must meet the same face).
	// contact under a tick out = no plan (would arm on a slide already riding)
	bool ab_plan_keep(const Vector3D& origin, const Vector3D& velocity, const float need, const float depth, const Budget& budget, ab_plan_t& out)
	{
		Vector3D xy(velocity.x, velocity.y, 0.f);

		ab_contact_t c;
		if (!ab_sweep_fall(origin, xy, velocity.z, depth, budget, c) || c.m_time < k_dt)
			return false;

		const Vector3D kept = ab_keep_velocity(xy, c.m_normal);
		if (Len2D(kept - xy) > 1.f)
		{
			const Vector3D first = c.m_normal;
			xy = kept;
			if (!ab_sweep_fall(origin, xy, velocity.z, depth, budget, c) || c.m_time < k_dt || Dot(c.m_normal, first) < k_same_face)
				return false;
		}

		const float g = W.Gravity;
		const float drop = origin.z - c.m_pos.z;
		const float vz_mag = std::sqrt((std::max)(velocity.z * velocity.z + 2.f * g * drop, 0.f));
		const float vz_hit = velocity.z - g * c.m_time < 0.f ? -vz_mag : vz_mag;

		out.m_keep = true;
		out.m_target = c.m_pos;
		out.m_normal = c.m_normal;
		out.m_drop = drop;
		out.m_vz_hit = vz_mag;
		out.m_ttc = c.m_time;
		out.m_result = ab_keep_speed(ab_clip_xy(Vector3D(xy.x, xy.y, vz_hit), c.m_normal), c.m_normal.z);
		out.m_floor = out.m_result;
		out.m_valid = out.m_result >= need;
		return out.m_valid;
	}

	// the cmd's move: the key share and direction whose acceleration turns velocity into want (the analog at 0 of the tick)
	void ab_steer(CUserCmd* pCommand, const PreState& pre, const Vector3D& velocity, const Vector3D& want)
	{
		const Vector3D delta(want.x - velocity.x, want.y - velocity.y, 0.f);
		const float need = Len2D(delta);

		float forward = 0.f, left = 0.f;
		if (need > 1.f)
		{
			const float rel = std::atan2(delta.y, delta.x) - BaseYaw(pCommand, pre) * DEG_TO_RAD;
			const float s = ab_strength(need, velocity.z);
			forward = std::cos(rel) * s;
			left = std::sin(rel) * s;
		}

		FeatureMove(pCommand, forward, left, true);
		DropRecorded(pCommand, MOVE_KEYS, false);
	}

	Vector3D ab_stop_want(const Vector3D& origin, const Vector3D& velocity, const Vector3D& target, const Vector3D& normal, const bool drop_in,
		float* out_dist = nullptr, float* out_want = nullptr)
	{
		const Vector3D to_target(target.x - origin.x, target.y - origin.y, 0.f);
		const float dist = Len2D(to_target);
		const float ttc = ab_time_to_contact(velocity.z, (std::max)(origin.z - target.z, 0.f));

		Vector3D want(0.f, 0.f, 0.f);
		float want_speed = 0.f;

		if (dist > 0.5f)
		{
			// drop in: over the patch asap, dead stop, straight fall (moving at contact + the late duck = fly past)
			const float arrive = drop_in ? k_dt : (std::max)(ttc * k_arrive_frac, k_dt);
			const float profile = (std::min)(dist / arrive, ab_stop_speed(dist, velocity.z));
			const float speed = Len2D(velocity);
			// no perp dash: it accelerated sideways at far spots, read as "never brakes"
			want_speed = (std::min)(profile, speed + k_air_veer_cap);
			want = Vector3D(to_target.x / dist * want_speed, to_target.y / dist * want_speed, 0.f);
		}

		// cs2 stops dead on a standable face met under 1 u/s flat (TryPlayerMove 0x1808e904b): a dead stop over a walkable
		// slope never bounces, so the stop keeps a creep downhill
		const float flat = std::sqrt(normal.x * normal.x + normal.y * normal.y);
		const float creep = Len2D(want);
		if (normal.z >= W.Standable && flat > 0.01f && creep < k_creep)
		{
			want.x += normal.x / flat * (k_creep - creep);
			want.y += normal.y / flat * (k_creep - creep);
		}

		if (out_dist)
			*out_dist = dist;
		if (out_want)
			*out_want = want_speed;

		return want;
	}

	struct ab_fly_t
	{
		bool valid = false;
		bool hit = false;
		bool snapped = false;
		int ticks = 0;
		int slides = 0;
		Vector3D out, end, normal;
		ab_state_t first;
	};

	// a flight on the air model from `from`, steered by the plan every tick, to the first contact (or the horizon)
	ab_fly_t ab_fly(AirModel::Player p, const ab_plan_t& plan, const bool drop_in, const Budget* budget, Vector3D* path = nullptr, int* path_n = nullptr)
	{
		ab_fly_t r;
		const float horizon = (std::min)(plan.m_ttc + k_fly_slack, k_fly_max);
		const int max_ticks = (std::max)(static_cast<int>(horizon / k_dt + 0.5f), 1);
		// far below: coasting ticks high over the target sweep in chords (a 1 s fall = 64 ticks of move + ground check)
		const float fine_z = plan.m_keep ? 3.4e38f : plan.m_target.z + k_fine_above;
		const int max_slides = g_ab_align ? k_align_slides : 0;

		AirModel::BumpLog log;
		AirModel::BumpLog* const saved = AirModel::Debug;

		for (int k = 0; k < max_ticks;)
		{
			if (budget && budget->expired())
				return r;
			if (path && *path_n < k_viz_max)
				path[(*path_n)++] = p.Origin;

			const Vector3D want = plan.m_keep ? ab_keep_velocity(p.Velocity, plan.m_normal) : ab_stop_want(p.Origin, p.Velocity, plan.m_target, plan.m_normal, drop_in);
			const Vector3D delta(want.x - p.Velocity.x, want.y - p.Velocity.y, 0.f);
			const float need = Len2D(delta);
			const bool wrote = need > 1.f;

			if (!wrote && k > 0 && p.Origin.z > fine_z)
			{
				const int n = (std::min)(k_coast_ticks, max_ticks - k);
				AirModel::Player q = p;
				for (int i = 0; i < n; ++i)
					AirModel::Free(W, q, 0.f, 0.f, 0.f);
				if (q.Origin.z > fine_z)
				{
					const Tr chord = Sweep(p.Origin, q.Origin, W.Mins, Vector3D(W.Maxs.x, W.Maxs.y, p.Ducked ? k_duck_hull_z : k_stand_hull_z));
					if (!chord.solid && !chord.hit())
					{
						p = q;
						k += n;
						continue;
					}
				}
			}

			log.Count = 0;
			AirModel::Debug = &log;
			if (wrote)
			{
				const float per = WT.MaxSpeed * WT.AirAccelerate * p.Friction * k_dt;
				AirModel::Tick(WT, p, delta.x / need, delta.y / need, per > 0.0001f ? (std::min)(need / per, 1.f) : 1.f);
			}
			else
				AirModel::Tick(WT, p, 0.f, 0.f, 0.f);
			AirModel::Debug = saved;

			if (k == 0)
				r.first = { p.Origin, p.Velocity };

			// the face: the first plane met that is no wall, else the first wall
			const AirModel::Bump* face = nullptr;
			const AirModel::Bump* wall = nullptr;
			int walls = 0;
			for (int i = 0; i < log.Count; ++i)
			{
				const AirModel::Bump& b = log.B[i];
				// stuck in solid: no verdict (a nofly, never a refusal toward RELEASE)
				if (b.Solid)
					return r;
				if (!(b.Fraction < 1.f))
					continue;
				if (std::fabs(b.Normal.z) >= k_wall_nz)
				{
					face = &b;
					break;
				}
				if (!wall)
					wall = &b;
				++walls;
			}

			const auto contact = [&](const Vector3D& n, const Vector3D& at, const bool snapped) {
				r.valid = true;
				r.hit = true;
				r.snapped = snapped;
				r.ticks = k;
				r.out = snapped ? Vector3D(p.Velocity.x, p.Velocity.y, 0.f) : p.Velocity;
				r.end = at;
				r.normal = n;
				return r;
			};
			const auto at = [](const AirModel::Bump& b) { return b.From + (b.To - b.From) * b.Fraction; };

			if (face)
				return contact(face->Normal, at(*face), false);
			if (wall && r.slides + walls > max_slides)
				return contact(wall->Normal, at(*wall), false);
			r.slides += walls;
			// the 2u ground check took it (no clip), or the tick ends inside 2u + a margin for the steer's error over a standable face
			const Vector3D top(W.Maxs.x, W.Maxs.y, p.Ducked ? k_duck_hull_z : k_stand_hull_z);
			if (p.OnGround || (p.Velocity.z <= 140.f && p.Origin.z <= fine_z))
			{
				const Tr g = Sweep(p.Origin, Vector3D(p.Origin.x, p.Origin.y, p.Origin.z - k_snap_reach), W.Mins, top);
				const bool standable = g.hit() && !g.solid && g.normal.z >= W.Standable;
				if (p.OnGround || standable)
					return contact(standable ? g.normal : Vector3D(0.f, 0.f, 1.f), p.Origin, true);
			}
			++k;
		}

		r.valid = true;
		return r;
	}

	float ab_fly_speed(const ab_fly_t& r)
	{
		if (!r.valid || !r.hit)
			return -1.f;
		return r.normal.z > 0.f ? ab_keep_speed(Len2D(r.out), r.normal.z) : -1.f;
	}

	AirModel::Player ab_player(const Vector3D& origin, const Vector3D& velocity, const bool ducked, const float remainder = 0.f, const bool apex = false)
	{
		AirModel::Player p;
		p.Origin = origin;
		p.Velocity = velocity;
		p.Remainder = remainder;
		p.Ducked = ducked;
		p.ApexPending = apex;
		p.Friction = velocity.z > 0.f && velocity.z <= 140.f ? 0.25f : 1.f;
		return p;
	}

	struct ab_gates_t
	{
		int yield = 0, off = 0, ground = 0, settle = 0, noscan = 0, noplan = 0, refused = 0, armed = 0, hold = 0, side = 0, blk = 0, snap = 0, nofly = 0;
		float best = -1.f, need = 0.f, spd = 0.f, ang = -1.f, rang = -1.f;
		long long fly_us = 0ll, span_us = 0ll; // longest flight / smallest budget span seen: nofly high + flyus > span = starved
		ULONGLONG next = 0ull;
	} g_gates;

	bool Debug() { return GET_VARIABLE(g_variables.m_debug_log, bool); }

	void ab_gates_report()
	{
		const ULONGLONG now = GetTickCount64();
		if (now < g_gates.next)
			return;

		auto& g = g_gates;
		if (Debug() && (g.yield || g.off || g.ground || g.settle || g.noscan || g.noplan || g.refused || g.armed || g.hold))
			MESSAGE_INFO("[ab] gates yield=%d off=%d ground=%d settle=%d noscan=%d noplan=%d refused=%d nofly=%d side=%d blk=%d snap=%d armed=%d hold=%d best=%.0f need=%.0f spd=%.0f ang=%.1f rang=%.1f flyus=%lld span=%lld",
				g.yield, g.off, g.ground, g.settle, g.noscan, g.noplan, g.refused, g.nofly, g.side, g.blk, g.snap, g.armed, g.hold, g.best, g.need, g.spd, g.ang, g.rang, g.fly_us, g.span_us);
		g = ab_gates_t{};
		g.next = now + 1000ull;
	}

	struct ab_verify_t
	{
		bool engine = false;
		float pred = -1.f;
		int ticks = -1;
		float err = -1.f;
		bool land = false;
		Vector3D land_pos, land_normal;
	};

	// this cmd's tick through the game's movement (as written so far), then the plan's flight on from its end
	ab_verify_t ab_verify(CUserCmd* pCommand, const ab_plan_t& plan, const bool drop_in, const bool lift, const bool ducked, const Budget& budget,
		Vector3D* path = nullptr, int* path_n = nullptr)
	{
		ab_verify_t v;
		TrialPlayer s, a;
		if (!TrialTick(pCommand, s, a) || !s.Ok || !a.Ok || !s.HasOrigin || !a.HasOrigin)
			return v;
		// plans fly the ducked frame: an unducked trial state is 9 under it till the late duck
		if (lift)
		{
			if (!(s.Flags & k_fl_ducking))
				s.Origin.z += k_duck_lift;
			if (!(a.Flags & k_fl_ducking))
				a.Origin.z += k_duck_lift;
		}

		v.engine = true;
		if (plan.m_first_ok)
			v.err = (a.Origin - plan.m_first.origin).Length();
		if (path && *path_n < k_viz_max)
			path[(*path_n)++] = s.Origin;

		const bool contact = (a.Flags & k_fl_onground) || a.Velocity.z > s.Velocity.z - W.Gravity * k_dt + 1.f;
		if (contact)
		{
			v.pred = ab_keep_speed(Len2D(a.Velocity), plan.m_normal.z);
			v.ticks = 0;
			v.land = true;
			v.land_pos = a.Origin;
			v.land_normal = plan.m_normal;
			if (path && *path_n < k_viz_max)
				path[(*path_n)++] = a.Origin;
			return v;
		}

		const ab_fly_t r = ab_fly(ab_player(a.Origin, a.Velocity, ducked), plan, drop_in, &budget, path, path_n);
		if (r.hit)
		{
			v.land = true;
			v.land_pos = r.end;
			v.land_normal = r.normal;
			if (path && *path_n < k_viz_max)
				path[(*path_n)++] = r.end;
		}
		if (r.valid)
		{
			v.pred = ab_fly_speed(r);
			v.ticks = r.ticks + 1;
		}
		return v;
	}

	struct ab_data_t
	{
		bool m_owns_cmd = false;
		bool m_found = false;
		bool m_keep = false;
		int m_armed_tick = 0;
		float m_entry_speed = 0.f;
		float m_gain = 0.f;
		float m_angle = 0.f;
		float m_result = 0.f;
		Vector3D m_target, m_normal;
		uint32_t m_last_cmd = 0;
		uint32_t m_clip_cmd = 0;
		float m_last_vz = 0.f;
		float m_last_speed = 0.f;
		bool m_jump_owed = false;
		int m_refused = 0;

		void disarm()
		{
			m_owns_cmd = false;
			m_found = false;
			m_keep = false;
			m_armed_tick = 0;
			m_entry_speed = 0.f;
			m_gain = 0.f;
			m_angle = 0.f;
			m_result = 0.f;
			m_target = Vector3D(0.f, 0.f, 0.f);
			m_normal = Vector3D(0.f, 0.f, 0.f);
			m_refused = 0;
		}

		void reset()
		{
			disarm();
			m_last_cmd = 0;
			m_clip_cmd = 0;
			m_last_vz = 0.f;
			m_last_speed = 0.f;
			m_jump_owed = false;
		}
	} g_data;

	// visualize: the armed plan's flight, the landing and its face (CreateMove writes, the paint thread reads)
	struct ab_viz_t
	{
		bool found = false;
		int n = 0;
		Vector3D path[k_viz_max];
		Vector3D land, normal;
	};
	std::mutex g_viz_mutex;
	ab_viz_t g_viz;
	Vector3D g_viz_path[k_viz_max];

	void ab_viz_clear()
	{
		std::lock_guard lock(g_viz_mutex);
		g_viz.found = false;
		g_viz.n = 0;
	}

	// a button held (pressed at 0 when it was up) or let go (at 0 when it was held) for the whole cmd
	void ab_button(CUserCmd* pCommand, const PreState& pre, const uint64_t button, const bool down)
	{
		TakeOver(pCommand, button, false);
		const bool was = (pre.HeldBefore & button) != 0;
		if (down != was)
			AddButtonStep(pCommand, button, down, 0.f);
		if (down)
			HoldRecorded(pCommand, button, !was);
		else
			DropRecorded(pCommand, button, was);
	}

	// true = it wrote this cmd's move
	bool ab_run(CUserCmd* pCommand, const PreState& pre, const bool yield)
	{
		auto& data = g_data;
		const uint32_t command = pCommand->CommandNumber;

		ab_gates_report();
		if (yield)
		{
			if (GET_VARIABLE(g_variables.m_mv_auto_bounce, bool))
				++g_gates.yield;
			return false;
		}

		data.m_owns_cmd = false;
		data.m_found = false;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const uintptr_t services = pawn ? TrickCore::Read<uintptr_t>(pawn, TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		if (!pPawn || !services || !pPawn->IsEntityAlive())
			return false;

		if (!GET_VARIABLE(g_variables.m_mv_auto_bounce, bool) || !BindActive(g_variables.m_mv_auto_bounce_key))
		{
			if (GET_VARIABLE(g_variables.m_mv_auto_bounce, bool))
				++g_gates.off;
			data.reset();
			return false;
		}

		if (MoveTypeNow() != MovementInternal::MOVETYPE_WALK)
		{
			data.reset();
			return false;
		}

		const bool jump_on = GET_VARIABLE(g_variables.m_mv_auto_bounce_jump, bool);
		const bool crouch = GET_VARIABLE(g_variables.m_mv_auto_bounce_crouch, bool);
		const bool debug = Debug();

		// the landing tick's bhop press of the last cmd took the owed jump
		if (data.m_jump_owed && BhopPressCommand + 1 == command && !pre.OnGround)
		{
			if (debug)
				MESSAGE_INFO("[ab] JUMP spd=%.0f pred=%.0f entry=%.0f sd=%.1f%s", Speed2D(pre.Velocity), data.m_result, data.m_entry_speed,
					ab_side_deg(pre.Velocity, data.m_normal), crouch ? " CROUCH" : "");
			data.reset();
			return false;
		}

		if (pre.OnGround)
		{
			++g_gates.ground;
			if (data.m_jump_owed && jump_on)
			{
				AutoBounceJumpCommand = command;
				if (crouch)
					g_duck = 1;
				if (debug)
					MESSAGE_INFO("[ab] JUMP on the ground spd=%.0f pred=%.0f entry=%.0f sd=%.1f%s", Speed2D(pre.Velocity), data.m_result, data.m_entry_speed,
						ab_side_deg(pre.Velocity, data.m_normal), crouch ? " CROUCH" : "");
			}
			data.reset();
			return false;
		}

		// the bhop presses the owed jump at the landing (its own timing): held for it every air cmd
		if (data.m_jump_owed && jump_on)
			AutoBounceJumpCommand = command;
		// air duck = feet up 9 at once: 9u more fall onto the face. armed cmds re-decide it late (set_duck)
		if (crouch && data.m_jump_owed)
			g_duck = 1;

		AirModel::Build(pawn, services, W);
		const float remainder = TrickCore::Read<float>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_flAccumulatedJumpError"), 0.f);
		const bool apex = TrickCore::Read<bool>(services, TrickCore::Field("CCSPlayer_MovementServices", "m_bJumpApexPending"), false);

		const bool ducked_now = (pre.Flags & k_fl_ducking) != 0;
		Vector3D origin = pre.Origin;
		const Vector3D velocity = pre.Velocity;
		g_mins = W.Mins;
		g_maxs = Vector3D(W.Maxs.x, W.Maxs.y, ducked_now ? k_duck_hull_z : k_stand_hull_z);
		// the duck lands inside the arming cmd's tick, before the move: plan from the ducked hull already
		if (crouch && !ducked_now)
		{
			origin.z += k_duck_lift;
			g_maxs.z = k_duck_hull_z;
		}
		const bool plan_ducked = crouch || ducked_now;

		// this tick ends on the ground: the bhop has it
		{
			AirModel::Player end = ab_player(pre.Origin, velocity, ducked_now, remainder, apex);
			AirModel::Tick(W, end, 0.f, 0.f, 0.f);
			if (end.OnGround)
				return false;
		}

		const float speed_2d = Speed2D(velocity);

		// contact watch, cmd start to cmd start: a steep-face clip never grounds, so this is what ends the arm.
		// gaps owned by the rides are bridged with that many ticks of gravity
		const float prev_vz = data.m_last_vz;
		const float prev_speed = data.m_last_speed;
		const int gap = static_cast<int>(command - data.m_last_cmd);
		const bool chained = data.m_last_cmd != 0 && gap >= 1 && gap <= k_settle_cmds;
		data.m_last_cmd = command;
		data.m_last_vz = velocity.z;
		data.m_last_speed = speed_2d;

		if (chained && velocity.z > prev_vz - W.Gravity * k_dt * static_cast<float>(gap) + k_clip_vz_eps)
		{
			if (debug && data.m_armed_tick > 0)
				MESSAGE_INFO("[ab] CONTACT plan=%s spd=%.0f->%.0f predicted=%.0f entry=%.0f vz=%.0f->%.0f", data.m_keep ? "keep" : "stop", prev_speed, speed_2d,
					data.m_result, data.m_entry_speed, prev_vz, velocity.z);
			data.disarm();
			data.m_clip_cmd = command;
			++g_gates.settle;
			return false;
		}
		if (data.m_clip_cmd != 0 && command - data.m_clip_cmd <= static_cast<uint32_t>(k_settle_cmds))
		{
			++g_gates.settle;
			return false;
		}

		const int tick = static_cast<int>(pre.TickBase);
		if (data.m_armed_tick > 0 && tick - data.m_armed_tick > k_arm_window)
		{
			data.disarm();
			data.m_jump_owed = false;
		}
		const bool armed = data.m_armed_tick > 0;

		const int raw_mode = GET_VARIABLE(g_variables.m_mv_auto_bounce_mode, int);
		const int mode = raw_mode >= 0 && raw_mode <= 2 ? raw_mode : 0;
		const bool drop_in = mode == 0;
		const bool keep_on = mode == 1;

		// gain over your own xy. drop in brakes to a dead stop first, so its bounce is judged alone
		const float entry = armed ? data.m_entry_speed : speed_2d;
		const float base = drop_in ? 0.f : entry;
		const float gain_min = (std::max)(GET_VARIABLE(g_variables.m_mv_auto_bounce_min_gain, float), 1.f);
		const float need = (std::max)(base + gain_min, drop_in ? k_drop_min_pay : 0.f);

		const float radius = k_scan_radius;
		const int rays = k_scan_rays;
		const float depth = k_scan_depth;
		const float reach = (std::max)(GET_VARIABLE(g_variables.m_mv_auto_bounce_reach, float), 16.f);

		// drop in: walk (cuts max speed = brake) and duck out of the owned cmds (the duck stays when the crouch plans it)
		const auto lock_input = [&]() {
			ab_button(pCommand, pre, IN_SPRINT, false);
			if (!crouch)
				g_duck = 0;
		};
		// unducked feet ride 9 under the plan: anything walkable-ish in their next 2 ticks (a ramp's high side) ducks now too
		const auto set_duck = [&](const Vector3D& target) {
			if (!crouch)
				return;
			bool due = ab_duck_due(origin.z, velocity.z, target.z);
			if (!due)
			{
				const float t = 2.f * k_dt;
				const Vector3D feet(origin.x, origin.y, origin.z - k_duck_lift);
				const Tr tr = Sweep(feet, Vector3D(feet.x + velocity.x * t, feet.y + velocity.y * t, feet.z + velocity.z * t - 0.5f * W.Gravity * t * t), g_mins,
					Vector3D(g_maxs.x, g_maxs.y, k_stand_hull_z));
				due = tr.solid || (tr.hit() && tr.normal.z > k_wall_nz);
			}
			g_duck = due ? 1 : 0;
		};
		const float stop_max_ttc = keep_on ? k_sweep_time : 1e9f;

		// a ducked brake gets a third of the wish; crouch / drop in brake unducked (the duck comes late / is let go)
		WT = W;
		if (ducked_now && !crouch && !drop_in)
			WT.MaxSpeed *= 0.34f;

		Budget budget;
		budget.Start(k_budget_share);
		{
			const long long span_us = budget.left_us();
			g_gates.span_us = g_gates.span_us > 0ll ? (std::min)(g_gates.span_us, span_us) : span_us;
		}
		// scan loops stop while the longest flight timed this cmd still fits (floor k_fly_reserve_us)
		long long fly_us = k_fly_reserve_us;

		g_ab_align = GET_VARIABLE(g_variables.m_mv_auto_bounce_align, bool);
		const AirModel::Player start = ab_player(origin, velocity, plan_ducked, remainder, apex);

		const bool viz_on = GET_VARIABLE(g_variables.m_mv_auto_bounce_visualize, bool);
		const auto verify = [&](const ab_plan_t& p) {
			int n = 0;
			const ab_verify_t v = ab_verify(pCommand, p, drop_in, crouch, plan_ducked, budget, viz_on ? g_viz_path : nullptr, &n);
			std::lock_guard lock(g_viz_mutex);
			g_viz.found = true;
			g_viz.n = viz_on ? n : 0;
			std::copy_n(g_viz_path, g_viz.n, g_viz.path);
			g_viz.land = v.land ? v.land_pos : p.m_target;
			g_viz.normal = v.land ? v.land_normal : p.m_normal;
			return v;
		};

		int flown = 0, refused = 0;
		const auto on_face = [](const ab_fly_t& r, const ab_plan_t& c) { return r.hit && Dot(r.normal, c.m_normal) >= k_same_face; };
		const auto accept = [&](ab_plan_t& c) {
			// the face must pay from vz alone: a glide onto flat floor is air strafe, not a bounce
			if (!c.m_valid || c.m_floor < gain_min || c.m_normal.z > k_min_face_nz || Len2D(c.m_target - origin) > reach)
				return false;

			// budget gone before the flight = no plan (an unflown far spot dashed at, refused, re-armed = sideways jerks)
			const long long fly_t0 = budget.used_us();
			ab_fly_t r = ab_fly(start, c, drop_in, &budget);
			fly_us = (std::max)(fly_us, budget.used_us() - fly_t0);
			g_gates.fly_us = (std::max)(g_gates.fly_us, fly_us);
			if (!r.valid)
			{
				++g_gates.nofly;
				c.m_valid = false;
				return false;
			}
			// a flight cut by the budget inside the aim / snap search is no verdict either: refused would count toward RELEASE
			bool starved = false;

			// pixel strip: flight lands off the face -> bisect the target along the slope (landed higher = too far uphill)
			const float flat = std::sqrt(c.m_normal.x * c.m_normal.x + c.m_normal.y * c.m_normal.y);
			if (!c.m_keep && r.hit && !on_face(r, c) && flat >= 0.01f)
			{
				const Vector3D up(-c.m_normal.x / flat, -c.m_normal.y / flat, 0.f);
				const Vector3D base_at = c.m_target;
				float lo = -k_aim_span, hi = k_aim_span;
				(r.end.z > base_at.z + 0.1f ? hi : lo) = 0.f;
				for (int i = 0; i < k_aim_steps && !budget.expired(); ++i)
				{
					ab_plan_t p = c;
					p.m_aim = (lo + hi) * 0.5f;
					p.m_target = Vector3D(base_at.x + up.x * p.m_aim, base_at.y + up.y * p.m_aim, base_at.z);
					const ab_fly_t t = ab_fly(start, p, drop_in, &budget);
					if (!t.valid)
					{
						starved = true;
						break;
					}
					if (on_face(t, p))
					{
						c = p;
						r = t;
						break;
					}
					(t.hit && t.end.z > base_at.z + 0.1f ? hi : lo) = p.m_aim;
				}
			}

			// walkable face: a tick ending inside the 2u ground check grounds you with no clip. slide the spot along the slope so
			// the last tick end sits above that band and the move itself hits the face
			if (r.snapped)
			{
				++g_gates.snap;
				if (!c.m_keep && flat >= 0.01f)
				{
					const Vector3D up(-c.m_normal.x / flat, -c.m_normal.y / flat, 0.f);
					const float rise = flat / (std::max)(c.m_normal.z, 0.1f);
					const Vector3D base_at = c.m_target;
					for (const float s : k_phase_shifts)
					{
						ab_plan_t p = c;
						p.m_aim = c.m_aim + s;
						p.m_target = Vector3D(base_at.x + up.x * s, base_at.y + up.y * s, base_at.z + s * rise);
						const ab_fly_t t = ab_fly(start, p, drop_in, &budget);
						if (!t.valid)
						{
							starved = true;
							break;
						}
						if (t.hit && !t.snapped && on_face(t, p))
						{
							c = p;
							r = t;
							break;
						}
					}
				}
			}

			if (starved)
			{
				++g_gates.nofly;
				c.m_valid = false;
				return false;
			}

			++flown;
			c.m_flown = true;
			c.m_pred = ab_fly_speed(r);
			c.m_pred_ticks = r.ticks;
			c.m_first_ok = !r.hit || r.ticks > 0;
			c.m_first = r.first;
			c.m_slides = r.slides;
			c.m_side = r.hit ? ab_side_deg(r.out, r.normal) : -1.f;
			const bool straight = c.m_side <= k_side_max;
			c.m_room = r.hit ? ab_exit_room(r.end, r.out) : 1.f;
			const bool clear = c.m_room >= 1.f;
			if (c.m_pred >= need && straight && clear && !r.snapped && (c.m_keep || on_face(r, c)))
				return true;

			if (!straight)
				++g_gates.side;
			if (!clear)
				++g_gates.blk;
			if (r.hit)
				g_gates.rang = std::acos(std::clamp(r.normal.z, -1.f, 1.f)) * RAD_TO_DEG;
			++refused;
			c.m_valid = false;
			return false;
		};

		const auto score = [](const ab_plan_t& p) { return p.m_flown ? p.m_pred : p.m_result; };

		// unarmed: every source runs, best flown speed wins. analytic under the best (+ hyst) skips its flight
		ab_plan_t stop;
		const auto beats = [&](const ab_plan_t& c) { return !stop.m_valid || c.m_result + k_plan_hyst > score(stop); };
		const auto take = [&](const ab_plan_t& c) {
			if (c.m_valid && (!stop.m_valid || score(c) > score(stop)))
				stop = c;
		};

		// one scan spot: the top face + every other slope its rays saw, each planned + flown, best flown kept (t = lookahead tick)
		float best_below = 0.f, best_ang = -1.f;
		const auto scan_at = [&](const Vector3D& at, const int t) {
			ab_hit_t hit, faces[k_scan_faces];
			Vector3D patch = at;
			int n_faces = 0;
			if (!ab_scan_below(at, radius, rays, depth, hit, &patch, &budget, faces, &n_faces))
				return false;

			for (int i = -1; i < n_faces && (i < 0 || !budget.cannot_fit(fly_us)); ++i)
			{
				const ab_hit_t& h = i < 0 ? hit : faces[i];
				ab_plan_t cand;
				const bool planned = ab_plan_stop(origin, velocity, h, i < 0 ? patch : h.m_pos, need, stop_max_ttc, cand);
				if (t == 0 && cand.m_result > best_below)
				{
					best_below = cand.m_result;
					best_ang = h.m_angle;
				}
				if (planned && beats(cand) && accept(cand))
				{
					cand.m_lookahead = t;
					take(cand);
				}
			}
			return true;
		};

		bool seen_below = false;
		if (!armed)
			seen_below = scan_at(origin, 0);

		// armed: committed spot only, never re-picked. release after k_refuse_release flights in a row say it can't pay
		bool held_refused = false;
		if (armed && !data.m_keep)
		{
			if (ab_plan_stop_at(origin, velocity, data.m_target, (std::max)(origin.z - data.m_target.z, 0.f) + 64.f, need, stop_max_ttc, stop))
				accept(stop);
			held_refused = stop.m_flown && !stop.m_valid;
		}

		if (!armed)
		{
			// wide first: cheap rays, best analytic flown first (after the lookahead it found the budget spent)
			if (drop_in)
			{
				ab_plan_t wide;
				if (ab_plan_wide(origin, velocity, need, reach, budget, fly_us, [&](ab_plan_t& c) { return beats(c) && accept(c); }, wide))
					take(wide);
			}

			const int max_ticks = static_cast<int>(k_lookahead_time / k_dt + 0.5f);
			const float gap_t = (std::max)(k_lookahead_step, k_lookahead_gap / (std::max)(speed_2d, 1.f));
			const int step = (std::max)(static_cast<int>(gap_t / k_dt + 0.5f), 1);

			for (int t = step; t <= max_ticks && !budget.cannot_fit(fly_us); t += step)
			{
				const float time = static_cast<float>(t) * k_dt;
				if (speed_2d * time > reach)
					break;
				scan_at(Vector3D(origin.x + velocity.x * time, origin.y + velocity.y * time, origin.z + velocity.z * time - 0.5f * W.Gravity * time * time), t);
			}
		}

		// armed keep stays keep, armed stop stays stop (no flip between the two mid-air)
		ab_plan_t keep;
		if (keep_on && (!armed || data.m_keep) && ab_plan_keep(origin, velocity, need, depth, budget, keep))
			accept(keep);

		const ab_plan_t* plan = keep.m_valid && (!stop.m_valid || score(keep) >= score(stop)) ? &keep : stop.m_valid ? &stop : nullptr;

		g_gates.refused += refused;
		if (!plan)
		{
			if (!armed)
			{
				++(seen_below ? g_gates.noplan : g_gates.noscan);
				if (best_below > g_gates.best)
				{
					g_gates.spd = speed_2d;
					g_gates.ang = best_ang;
				}
				g_gates.best = (std::max)({ g_gates.best, best_below, keep.m_result });
				g_gates.need = need;
				data.disarm();
				return false;
			}
			// held spot pays under your entry speed / flights keep saying it misses: braking on only eats your speed
			const bool losing = !data.m_keep && !held_refused && stop.m_result < (drop_in ? need : base);
			if (losing || (held_refused && ++data.m_refused >= k_refuse_release))
			{
				if (debug)
					MESSAGE_INFO("[ab] RELEASE spd=%.0f vz=%.0f rang=%.1f sd=%.1f%s", speed_2d, velocity.z, g_gates.rang, stop.m_side, losing ? " LOSING" : "");
				data.disarm();
				data.m_jump_owed = false;
				return false;
			}
			++g_gates.hold;

			const float ttc_hold = ab_time_to_contact(velocity.z, (std::max)(origin.z - data.m_target.z, 0.f));
			if (data.m_keep)
				ab_steer(pCommand, pre, velocity, ab_keep_velocity(velocity, data.m_normal));
			else
				ab_steer(pCommand, pre, velocity, ab_stop_want(origin, velocity, data.m_target, data.m_normal, drop_in));

			if (drop_in)
				lock_input();
			set_duck(data.m_target);

			data.m_found = true;
			data.m_owns_cmd = true;

			ab_plan_t held;
			held.m_keep = data.m_keep;
			held.m_target = data.m_target;
			held.m_normal = data.m_normal;
			held.m_ttc = ttc_hold;

			const ab_verify_t v = verify(held);
			if (v.ticks >= 0)
				data.m_result = v.pred;

			if (debug)
				MESSAGE_INFO("[ab] HOLD %s ttc=%.3f spd=%.0f vz=%.0f fly=%d/%d eng=%.0f(%d) us=%lld%s%s", data.m_keep ? "KEEP" : drop_in ? "DROP" : "STOP", ttc_hold,
					speed_2d, velocity.z, flown, refused, v.pred, v.ticks, budget.used_us(), held_refused ? " REFUSED" : "", g_duck == 1 ? " DUCK" : "");
			return true;
		}

		if (!armed)
			data.m_entry_speed = speed_2d;
		++g_gates.armed;

		data.m_armed_tick = tick;
		data.m_refused = 0;
		data.m_jump_owed = true;
		data.m_found = true;
		data.m_keep = plan->m_keep;
		data.m_target = plan->m_target;
		data.m_normal = plan->m_normal;
		data.m_angle = std::acos(std::clamp(plan->m_normal.z, -1.f, 1.f)) * RAD_TO_DEG;
		data.m_result = score(*plan);
		data.m_gain = data.m_result - base;
		if (jump_on)
			AutoBounceJumpCommand = command;

		float dist = Len2D(plan->m_target - origin);
		float want = 0.f;

		if (plan->m_keep)
		{
			const Vector3D kept = ab_keep_velocity(velocity, plan->m_normal);
			want = Len2D(kept);
			ab_steer(pCommand, pre, velocity, kept);
		}
		else
			ab_steer(pCommand, pre, velocity, ab_stop_want(origin, velocity, plan->m_target, plan->m_normal, drop_in, &dist, &want));

		if (drop_in)
			lock_input();
		set_duck(plan->m_target);

		data.m_owns_cmd = true;

		const ab_verify_t v = verify(*plan);
		if (v.ticks >= 0)
			data.m_result = v.pred;

		if (debug)
		{
			const CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
			MESSAGE_INFO("[ab] %s ang=%.1f drop=%.1f vz=%.0f->%.0f res=%.0f flr=%.0f (keep=%.0f%s stop=%.0f%s) gain=%.0f base=%.0f entry=%.0f "
				"spd=%.0f dist=%.1f want=%.0f ttc=%.3f la=%d pl=%.2f aim=%.2f al=%d sd=%.1f rm=%.2f fwd=%.2f left=%.2f fly=%d/%d pred=%.0f(%d) eng=%.0f(%d) err=%.2f auth=%.1f us=%lld rsv=%lld%s%s",
				plan->m_keep ? "KEEP" : drop_in ? "DROP" : "STOP", data.m_angle, plan->m_drop, velocity.z, plan->m_vz_hit, plan->m_result, plan->m_floor, keep.m_result,
				keep.m_valid ? "" : "x", stop.m_result, stop.m_valid ? "" : "x", data.m_gain, base, data.m_entry_speed, speed_2d, dist, want, plan->m_ttc,
				plan->m_lookahead, plan->m_place, plan->m_aim, g_ab_align ? plan->m_slides : -1, plan->m_side, plan->m_room, pBase->ForwardMove, pBase->SideMove,
				flown, refused, plan->m_pred, plan->m_pred_ticks, v.pred, v.ticks, v.err, ab_accel_speed(), budget.used_us(), fly_us,
				budget.expired() ? " BUDGET" : "", g_duck == 1 ? " DUCK" : "");
		}
		return true;
	}
}

namespace MovementInternal
{
	uint32_t AutoBounceJumpCommand = 0;

	bool AutoBounce(CUserCmd* pCommand, const PreState& pre, bool yield)
	{
		AutoBounceJumpCommand = 0;
		g_duck = -1;
		const bool owns = pCommand && pCommand->CSGOUserCmd.BaseUserCmd && ab_run(pCommand, pre, yield);
		if (g_duck >= 0)
			ab_button(pCommand, pre, IN_DUCK, g_duck == 1);
		if (!owns && !yield)
			ab_viz_clear();
		return owns;
	}

	void ResetAutoBounce()
	{
		g_data.reset();
		AutoBounceJumpCommand = 0;
		ab_viz_clear();
	}

	// the armed plan's flight from your body to the contact, ring on the face it drops onto, arrow = the bounce's way out
	void DrawAutoBounce()
	{
		if (!GET_VARIABLE(g_variables.m_mv_auto_bounce, bool) || !GET_VARIABLE(g_variables.m_mv_auto_bounce_visualize, bool))
			return;

		static ab_viz_t v;
		{
			std::lock_guard lock(g_viz_mutex);
			if (!g_viz.found)
				return;
			v.found = true;
			v.n = g_viz.n;
			std::copy_n(g_viz.path, g_viz.n, v.path);
			v.land = g_viz.land;
			v.normal = g_viz.normal;
		}

		const c_color& col = GET_VARIABLE(g_variables.m_mv_auto_bounce_visualize_color, c_color);
		const Colors color(col[0], col[1], col[2], col[3]);
		const auto line = [&](const Vector3D& a, const Vector3D& b) { TrickCore::DrawPlainLine(a, b, color, 1.5f); };

		CGameSceneNode* node = Globals::LocalPlayerPawn ? Globals::LocalPlayerPawn->GetSceneNode() : nullptr;
		if (v.n >= 2 && node)
		{
			line(node->GetAbsOrigin(), v.path[1]);
			for (int i = 1; i + 1 < v.n; i++)
				line(v.path[i], v.path[i + 1]);
		}

		// no trace on the paint thread: the stored landing and face
		const Vector3D n = v.normal.Length() > 0.5f ? Unit(v.normal) : Vector3D(0.f, 0.f, 1.f);
		const Vector3D centre = v.land + n * 0.5f;

		constexpr int k_pts = 24;
		constexpr float k_rad = 16.f;
		const Vector3D up = std::fabs(n.z) < 0.99f ? Vector3D(0.f, 0.f, 1.f) : Vector3D(1.f, 0.f, 0.f);
		const Vector3D u = Unit(Cross(n, up));
		const Vector3D w = Cross(n, u);
		Vector3D ring[k_pts];
		for (int i = 0; i < k_pts; i++)
		{
			const float a = 6.28318530718f * static_cast<float>(i) / static_cast<float>(k_pts);
			ring[i] = centre + u * (std::cos(a) * k_rad) + w * (std::sin(a) * k_rad);
		}

		// one convex fill (a flat fan off the first point), skipped when a vertex is off screen
		Vector2D screen[k_pts];
		bool on_screen = true;
		for (int i = 0; i < k_pts && on_screen; i++)
			on_screen = Math::WorldToScreen(ring[i], screen[i]);
		if (on_screen)
		{
			const Colors fill(col[0], col[1], col[2], static_cast<int>(col[3] * 0.25f));
			for (int i = 1; i + 1 < k_pts; i++)
				RenderStackSystem::Triangle::FillFlat(screen[0], screen[i], screen[i + 1], fill);
		}
		for (int i = 0; i < k_pts; i++)
			line(ring[i], ring[(i + 1) % k_pts]);

		// arrow: bounce direction = last flight segment clipped onto the face
		if (v.n >= 2)
		{
			const Vector3D in = v.path[v.n - 1] - v.path[v.n - 2];
			Vector3D dir = in - n * Dot(in, n);
			if (dir.Length() > 0.01f)
			{
				dir = Unit(dir);
				const Vector3D side = Cross(n, dir);
				const Vector3D tip = centre + dir * (k_rad + 12.f);
				line(centre + dir * k_rad, tip);
				line(tip, tip - dir * 6.f + side * 4.f);
				line(tip, tip - dir * 6.f - side * 4.f);
			}
		}
	}
}
