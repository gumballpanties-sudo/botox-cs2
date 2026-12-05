#pragma once
#include "pixel_search.h"
#include "selected_edge.h"
#include "always_strafe.h"
#include <string>
#include <cmath>
#include <algorithm>
#include <limits>

namespace mori::movement::pixelsurf::recovered
{
// D27970's value settings. All affect the recovered planner; menu/bind and
// indicator choices stay in the host feature rather than donor globals.
struct PixelSettings
{
    bool cpp_backend=false;
    float search_angle=45,minimum_speed=0,grab_range=512;
    int search_steps=8;
    bool crouch_if_needed=true,strafe_to_edge=true,only_edges_ahead{},speed_boost=true,
         only_with_keys{},no_braking{},reverse_at_end{},always_strafe{};
    float cpu_ms=4;int intervals=1200;
    template<class F>void Visit(F f)
    {
        /* retired: f("cpp_backend",cpp_backend); */f("search_angle",search_angle);f("search_steps",search_steps);
        f("strafe_to_edge",strafe_to_edge);f("only_edges_ahead",only_edges_ahead);
        f("always_strafe",always_strafe);
        f("cpu_ms",cpu_ms);f("intervals",intervals);
    }
};
void normalize(PixelSettings &) noexcept;
PixelOptions pixel_options(const PixelSettings &) noexcept;
struct PixelStatus
{
    bool owns{},hit{},predicting{},approaching{};
    unsigned intervals{},surfaces{},queries{};
    Vec3 target;
    SelectedEdge edge;
    bool selected_edge{},predicted_arrival{};float edge_normal[2]{},edge_point[3]{};
    const char *reason="not active";
    unsigned changed_fields{},decision{}; // 0 new,1 negative reuse,2 checked replay,3 budget,4 replan
    bool budget_limited{};
    PlanProfile profile;
    unsigned refresh_attempts{},refresh_accepted{},refresh_queries{},admission_rejections{},refresh_result{},search_outcome{};
    double refresh_ms{};
    bool search_incomplete{};
};
struct Admission
{
    double remaining_ms=std::numeric_limits<double>::infinity();
    unsigned remaining_queries=~0u;
    bool profiling{};
    double refresh_ms{};
    unsigned refresh_queries{};
};
class PixelControl
{
public:
    bool select(TraceContext &movement_trace,TraceContext &surface_trace,const ModelRules &,
                const NativeSnapshot &,const ModelState &,const CommandFrame &,const PixelSettings &,
                int command_sequence,int native_tick,void *user,bool (*commit)(void *,const CommandFrame &),Admission admission={});
    void reset() noexcept;
    const PixelStatus &status() const noexcept{return status_;}
    bool simulate(TraceContext &trace,const ModelRules &rules,const ModelState &state,const CommandFrame &command,ModelState &out)
    {
#if 0 // Archived comparison implementation.
        if(using_cpp_)return cpp_.simulate(trace,rules,state,command,out);
#endif
        return search_.simulate(trace,rules,state,command,out);
    }
private:
#if 0 // Keep source, exclude runtime allocation/dispatch.
    CppBackend cpp_;bool using_cpp_{};
#endif
    struct Observation
    {
        int sequence=-1,tick=-1;
        Vec3 origin,velocity;
        bool airborne{},selected{};
    };
    bool observe(const ModelState &,int sequence,int tick,float gravity,float radius);
    bool select_always(TraceContext &,TraceContext &,const ModelRules &,const ModelState &,
                       const CommandFrame &,const PixelSettings &,int,int,float,bool,void *,
                       bool (*)(void *,const CommandFrame &),Admission);
    EdgeApproach approach_;
    bool always_mode_{},always_published_{},always_approaching_{};
    PixelSearch search_;
    PixelCache cache_;
    PixelSurfaces surfaces_;
    PixelResult result_;
    std::array<Observation,64> observed_{};
    PixelStatus status_;
    int sequence_=-1,tick_=-1;
    bool initialized_{},selected_{};
    bool refresh_tried_{};
    unsigned negative_outcome_{};
    CommandFrame refresh_input_;
    CommandFrame original_,published_;
    ModelState state_;
    ModelRules rules_;
    PixelOptions options_;
    float radius_{};
    std::string failure_;
};
} // namespace mori::movement::pixelsurf::recovered
