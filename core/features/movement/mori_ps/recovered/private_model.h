#pragma once
#include "values.h"
#include <memory>
#include <string_view>

namespace mori::movement::pixelsurf::recovered
{
using ModelRules=ValueBlock<0x148>;
using IntervalInput=ValueBlock<0x48>;
using StepReport=ValueBlock<0xd8>;
// Value-owned command transport used by AC9700/AC9880. These are donor
// formats, independent of CS2 protobuf layouts and allocators.
struct CommandStep
{
    std::uint64_t button{};
    std::uint8_t pressed{};
    std::array<std::byte,3> padding{};
    float when{},forward_delta{},left_delta{},yaw_delta{};
    std::uint8_t has_forward{},has_left{},has_yaw{},reserved{};
    float pitch_delta{};
    std::uint8_t has_pitch{};
    std::array<std::byte,3> tail{};
};
struct CommandFrame
{
    float forward{},left{},yaw{},pitch{},up{},roll{};
    std::uint64_t held{},changed{},scroll{};
    std::array<CommandStep,64> steps{};
    std::array<std::int32_t,64> indices{};
    std::uint32_t count{};
    std::array<std::byte,12> tail{};
};
using CommandHistory=ValueBlock<0x298>;
using TextureOptions=ValueBlock<8>;
using TextureResult=ValueBlock<0xcd0>;
// C5A680 calls, AC8A20 interval calls, C5A3B0 command decodes.
struct SearchWork {std::uint32_t partial_trials{},simulated_intervals{},command_decodes{};};
static_assert(sizeof(CommandStep)==0x28);
static_assert(offsetof(CommandStep,when)==0xc);
static_assert(offsetof(CommandStep,has_pitch)==0x24);
static_assert(sizeof(CommandFrame)==0xb40);
static_assert(offsetof(CommandFrame,steps)==0x30);
static_assert(offsetof(CommandFrame,count)==0xb30);
struct Hull {Vec3 mins,maxs;};
struct TraceResult
{
    Vec3 end,normal;
    float fraction=1;
    std::uint8_t all_solid{};
    std::array<std::byte,3> padding{};
    std::uint64_t entity{};
    std::array<std::byte,24> contact_data{};
    std::uint32_t surface_index=0xffffffffu;
    std::uint32_t tail{};
};
static_assert(sizeof(TraceResult)==0x48);
static_assert(offsetof(TraceResult,entity)==0x20);
using TraceCallback=bool (*)(void *,const Vec3 *,const Vec3 *,const Hull *,TraceResult *,float *);
using SinCosCallback=void (*)(float,float *,float *);
struct TraceContext
{
    void *user{};
    TraceCallback trace{};
    SinCosCallback sincos{};
    std::uint8_t failed{};
    std::array<std::byte,3> padding{};
    std::uint32_t trace_count{};
    float surface_friction=1;
    std::array<std::byte,0x24> reserved{};
};
static_assert(sizeof(TraceContext)==0x48);
static_assert(offsetof(TraceContext,failed)==0x18);
static_assert(offsetof(TraceContext,surface_friction)==0x20);

// Independent copied-state simulation. The recovered component only knows the
// supplied trace callback, physics values and movement intervals; it has no
// pawn pointer, game command, prediction manager, menu or hook dependency.
class PrivateModel
{
public:
    PrivateModel();
    ~PrivateModel();
    PrivateModel(const PrivateModel &)=delete;
    PrivateModel &operator=(const PrivateModel &)=delete;
    bool initialize();
    bool ready() const noexcept;
    // AC2C60: recover the donor's quantized / ballistic input velocity in a
    // copied native capture before converting it to ModelState.
    bool reconstruct_velocity(NativeSnapshot &,const ModelRules &) const;
    bool step(TraceContext &,const ModelRules &,ModelState &,const IntervalInput &,StepReport * =nullptr) const;
    bool command(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                 ModelState &result,CommandHistory * =nullptr) const;
    // C614D0, including its original candidate, stance and fractional-time
    // searches. Success here means the search ran; result[0] is the donor's
    // signed plan status. No command or pawn is committed by this interface.
    bool texturebug(TraceContext &,const ModelRules &,const ModelState &,const CommandFrame &,
                    const TextureOptions &,std::int32_t sequence,bool alternate,
                    TextureResult &,SearchWork * =nullptr) const;
    std::string_view error() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace mori::movement::pixelsurf::recovered
