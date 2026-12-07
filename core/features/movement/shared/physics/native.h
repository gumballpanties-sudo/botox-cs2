#pragma once
#include "physics.h"
#include <array>
#include <cstdint>
namespace movement::shared
{
void initialize();
bool velocity_encoding(void *pawn,std::array<physics::Coder_t,3> &);
// SEH guarded memcpy
bool copy(const void *from,void *to,std::size_t size);
// client.dll movement trace (build 14201 RVAs 0x8e0b20 / 0x8bdac0 / 0x8e11e0, found by signature)
struct TraceApi
{
    using Hull=void(__fastcall *)(void *context,void *result,const void *start,const void *end,const void *bounds,void *filter);
    using Filter=void *(__fastcall *)(void *filter,void *pawn,std::uint64_t mask,int group);
    using Mask=std::uint64_t(__fastcall *)(void *movement);
    Hull hull{};Filter filter{};Mask mask{};std::uint32_t context{};
    bool ready() const {return hull&&filter&&mask&&context&&context<0x2000;}
};
const TraceApi &trace_api();
}
