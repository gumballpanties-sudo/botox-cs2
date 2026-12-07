#pragma once

// the trial end of the cmd's pick, for the next cmd's root check (head_surf.cpp PlanCheck). No thread_local in this dll.

namespace head_audit
{
	template <class V> inline void vector(float* out, const V& v) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }
	inline bool picked_ok = false;
	inline float picked_origin[3]{}, picked_velocity[3]{};
	template <class Plan, class Result> inline void selected(const Plan&, float, const Result& r, const char*)
	{
		picked_ok = r.Ok;
		vector(picked_origin, r.Origin);
		vector(picked_velocity, r.Velocity);
	}
}
