#pragma once
#include "recovered/private_model.h"
#include <array>
#include <bit>
#include <algorithm>
namespace mori::movement::pixelsurf
{
// Exact query/result reuse inside ONE synchronous search invocation. No position
// rounding, approximate rays, skipped candidates or cross-command world cache.
class TraceCache
{
    struct alignas(64) Entry
    {
        std::array<std::uint32_t,13> key{};
        float friction{};
        recovered::TraceResult value;
    };
    static_assert(sizeof(Entry)==128);
    std::array<Entry,16384> entries_{};
    // Keep admission tags compact so misses do not fetch full trace entries.
    std::array<std::uint64_t,16384> tags_{};
    unsigned generation_{};
public:
    unsigned queries{},hits{},misses{},collisions{};
    void begin()
    {
        if(++generation_==0){tags_.fill(0);generation_=1;}
        queries=hits=misses=collisions=0;
    }
    template<class Native>
    bool query(const recovered::Vec3 &a,const recovered::Vec3 &b,const recovered::Hull &h,bool surface,
               recovered::TraceResult &out,float &friction,Native native)
    {
        ++queries;
        const std::array<std::uint32_t,13> key{
            std::bit_cast<std::uint32_t>(a.x),std::bit_cast<std::uint32_t>(a.y),std::bit_cast<std::uint32_t>(a.z),
            std::bit_cast<std::uint32_t>(b.x),std::bit_cast<std::uint32_t>(b.y),std::bit_cast<std::uint32_t>(b.z),
            std::bit_cast<std::uint32_t>(h.mins.x),std::bit_cast<std::uint32_t>(h.mins.y),std::bit_cast<std::uint32_t>(h.mins.z),
            std::bit_cast<std::uint32_t>(h.maxs.x),std::bit_cast<std::uint32_t>(h.maxs.y),std::bit_cast<std::uint32_t>(h.maxs.z),std::uint32_t(surface)};
        const auto pair=[&](unsigned i){return std::uint64_t(key[i])|(std::uint64_t(key[i+1])<<32);};
        std::uint64_t hash=pair(0)*0x9e3779b185ebca87ull^pair(2)*0xc2b2ae3d27d4eb4full^
            pair(4)*0x165667b19e3779f9ull^pair(6)*0x85ebca77c2b2ae63ull^
            pair(8)*0x27d4eb2f165667c5ull^pair(10)*0xd6e8feb86659fd93ull^std::uint64_t(key[12])*0xa0761d6478bd642full;
        // Float exponents/integer coordinates often have identical low bits.
        // Fold all bits into the table index before its power-of-two mask.
        hash^=hash>>33;hash*=0xff51afd7ed558ccdull;hash^=hash>>33;
        const auto tag=(std::uint64_t(generation_)<<32)|std::uint32_t(hash);
        Entry *slot=nullptr;
        std::uint64_t *slot_tag=nullptr;
        for(unsigned probe=0;probe<4;++probe)
        {
            const auto index=(hash+probe)&(entries_.size()-1);
            const auto saved=tags_[index];
            if(unsigned(saved>>32)!=generation_){slot=&entries_[index];slot_tag=&tags_[index];break;}
            if(saved==tag&&entries_[index].key==key)
            {
                ++hits;
                const auto &e=entries_[index];
                // The native adapter deliberately leaves these opaque bytes
                // untouched. Preserve the caller's values on a cache hit too.
                out.end=e.value.end;out.normal=e.value.normal;out.fraction=e.value.fraction;out.all_solid=e.value.all_solid;out.entity=e.value.entity;
                std::copy_n(e.value.contact_data.begin()+8,16,out.contact_data.begin()+8);out.surface_index=e.value.surface_index;
                friction=e.friction;return true;
            }
            ++collisions;
        }
        ++misses;
        if(!native(out,friction))return false;
        if(slot){slot->key=key;slot->value=out;slot->friction=friction;*slot_tag=tag;}
        return true;
    }
};
}
