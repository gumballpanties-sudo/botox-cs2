#pragma once
#include "private_model.h"
#include "profiling.h"
#include <memory>
#include <string_view>

namespace mori::movement::pixelsurf::recovered
{
using PixelOptions=ValueBlock<0x1c>;
using PixelCache=ValueBlock<0x2c8>;
using PixelResult=ValueBlock<0x1010>;
using PixelStats=ValueBlock<0x1d8>;
using PixelBudget=ValueBlock<0x58>;
using PixelSurfaces=ValueBlock<0x1280>;
using PixelSurface=ValueBlock<0x48>;
using PixelCandidates=ValueBlock<0x1904>;
struct PixelRetry
{
    std::uint64_t key{};
    int until{};
    bool skipped{};
};
struct PixelContext
{
    void *user{};
    TraceCallback trace{};
    SinCosCallback sincos{};
    std::uint8_t failed{};
    std::array<std::byte,3> padding{};
    std::uint32_t trace_count{};
    float surface_friction=1;
    std::uint32_t reserved{};
    PixelBudget *budget{};
    void *dispatch_user{},*dispatch{};
    ModelRules rules;
    // BCF1D0 +18: horizontal half-width, not crouch progress.
    float hull_radius=16;
    std::uint32_t tail{};
};
static_assert(offsetof(PixelContext,rules)==0x40);
static_assert(sizeof(PixelContext)==0x190);

// D2D330/D30530 and their original geometry, candidate/continuation search,
// subtick synthesis and private simulation. Buffers containing internal vector
// pointers remain owned by this component and never cross the game boundary.
class PixelSearch
{
public:
    PixelSearch();
    ~PixelSearch();
    PixelSearch(const PixelSearch &)=delete;
    PixelSearch &operator=(const PixelSearch &)=delete;
    bool initialize();
    bool continue_search(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                 const PixelOptions &,int sequence,PixelCache &,PixelResult &,PixelStats &,
                 unsigned interval_limit=1200,double time_limit_ms=4,float hull_radius=16);
    bool search(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                const PixelOptions &,int sequence,PixelSurfaces &,PixelResult &,PixelStats &,
                unsigned interval_limit=1200,double time_limit_ms=4,float hull_radius=16,
                TraceContext *surface_trace=nullptr);
    bool plan(TraceContext &movement_trace,TraceContext &surface_trace,const ModelRules &,
              const ModelState &,const CommandFrame &,const PixelOptions &,int command_sequence,
              float hull_radius,PixelCache &,PixelSurfaces &,PixelResult &,PixelStats &,bool &continued,
              unsigned interval_limit=1200,double time_limit_ms=4,PixelRetry *retry=nullptr,PlanProfile *profile=nullptr);
    // Geometry acquisition and an explicitly confined search for Always strafe.
    // The latter never invokes the global collector or adds another edge.
    bool collect(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                 const PixelOptions &,int,float,PixelSurfaces &,PixelStats &,unsigned,double);
    bool plan_locked(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                     const PixelOptions &,int,float,PixelCache &,PixelSurfaces &,PixelResult &,
                     PixelStats &,bool &,unsigned,double,PlanProfile * =nullptr);
    bool hull_radius(const NativeSnapshot &,const ModelRules &,float &);
    bool observe(PixelCache &,const ValueBlock<0x3c> &,const void *surface,float gravity_per_tick,float hull_radius);
    bool release(PixelResult &);
    bool publish(const ModelState &,const CommandFrame &,const PixelResult &,CommandFrame &);
    bool retain(PixelCache &,const PixelResult &,int command_sequence,int native_tick,bool continuing=false);
    void clear(PixelCache &) noexcept;
    bool copy_cache(const PixelCache &,PixelCache &fresh_destination);
    bool entry(std::uint32_t rva,void (*invoke)(void *,void *),void *user);
    bool simulate(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,ModelState &);
    void reset() noexcept;
    std::size_t allocations() const noexcept;
    std::string_view error() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace mori::movement::pixelsurf::recovered
