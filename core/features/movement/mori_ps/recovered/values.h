#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace mori::movement::pixelsurf::recovered
{
// Recovered value formats, not offsets into live CS2 objects. Unknown members
// remain byte-owned until their consumers are recovered; copying a state must
// preserve them. No protobuf arena, live pawn or engine cache is owned here.
template<std::size_t Size> struct ValueBlock
{
    std::array<std::byte, Size> bytes{};
    template<class T> T read(std::size_t offset) const noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>);
        T value;
        std::memcpy(&value,bytes.data()+offset,sizeof(value));
        return value;
    }
    template<class T> void write(std::size_t offset,const T &value) noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>);
        std::memcpy(bytes.data()+offset,&value,sizeof(value));
    }
};
struct Vec3 { float x{},y{},z{}; };
struct TickTime { std::int32_t tick{};float fraction{}; };
static_assert(sizeof(TickTime)==8);
using NativeSnapshot = ValueBlock<0x150>;
using ModelState = ValueBlock<0x129>;
using Quantizer = ValueBlock<0x1b>;
struct SampleState
{
    Vec3 origin,velocity;
    float duck_amount{},surface_friction{},max_speed{},stamina{};
    std::uint8_t grounded{},ducked{},duck_transition{},valid{},duck_flag{};
    std::array<std::byte,3> padding{};
};
static_assert(sizeof(Vec3)==12);
static_assert(sizeof(ModelState)==0x129);
static_assert(sizeof(NativeSnapshot)==0x150);
static_assert(sizeof(SampleState)==0x30);
static_assert(offsetof(SampleState,grounded)==0x28);
static_assert(offsetof(SampleState,duck_flag)==0x2c);

// Donor RVAs AC92F0, AC91D0, AC3510 and AC2910. Keep evaluation order and
// floating-point conversions consistent with those routines.
ModelState make_model_state(const NativeSnapshot &) noexcept;
SampleState sample_state(const ModelState &) noexcept;
void sanitize_state(ModelState &,float maximum_velocity) noexcept;
float quantize(const Quantizer &,float value) noexcept;
// AC2A40 / AC2B20: the donor represents movement time as tick + fraction.
TickTime normalize_time(TickTime) noexcept;
TickTime subtract_time(TickTime,TickTime) noexcept;
} // namespace mori::movement::pixelsurf::recovered
