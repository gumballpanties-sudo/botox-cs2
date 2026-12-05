#pragma once

// Mori's head surf diagnostics rows (solace_port/head_diagnostics.h), kept so head_surf.cpp / edge_policy.cpp stay Mori's text.
// Never enabled in botox (no recorder / csv export): every write below is dead. No thread_local in this dll.

#include <cstdint>

namespace head_audit
{
	enum class Path : unsigned { none, rail, lip, plane, recovery, texture };

	struct Row
	{
		unsigned actor{}, command{}, callbacks = 1, path{}, trials{}, native_mismatches{};
		bool root_valid{}, normal_valid{};
		bool active{}, owns{}, caught{}, observed_hit{}, forecast{}, final{}, reverse_brake = true, endpoint{};
		int endpoint_side{}, triangle = -1, kind = -1, group = -1;
		float root[3]{}, velocity[3]{}, predicted[3]{}, predicted_velocity[3]{};
		float normal[2]{}, heading[2]{}, input[3]{}, selected[3]{}, emitted[3]{};
		double gap{}, position{}, from{}, to{}, length{}, projected_position{}, braking_distance{};
		double old_from{}, old_to{}, milliseconds{}, command_ms{};
		unsigned joins{}, blocked{}, unknown{}, forward_catches{}, opposing_catches{}, rescues{};
		bool budget_limited{}, prior_validated{}, approach_checked{}, approach_supported{};
		unsigned travel_rejected{};
		float remainder{};
		std::uint64_t witness_id{};
		char reason[96]{};
	};

	constexpr bool enabled = false;
	inline Row current;
	inline bool in_head = false;
	inline std::uint64_t last_trial_id = 0;

	inline void reason(const char*) {}
	struct Scope {};
	template <class V> inline void vector(float* out, const V& v) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }
	// botox: the trial end of the cmd's pick, for the next cmd's root check (head_surf.cpp PlanCheck)
	inline bool picked_ok = false;
	inline float picked_origin[3]{}, picked_velocity[3]{};
	template <class Plan, class Result> inline void selected(const Plan&, float, const Result& r, const char*)
	{
		picked_ok = r.Ok;
		vector(picked_origin, r.Origin);
		vector(picked_velocity, r.Velocity);
	}
	inline void endpoint(double, double, double, double, double, int) {}
}
