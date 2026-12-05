#pragma once
#include "geometry.h"
#include <Windows.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#undef min
#undef max

// Mori CPrediction/native_contract.h (the part the traces need) + velocity_jumpbug_native.h, fireman-only copies.
// Build 14201 = installed client.dll (timestamp / image size / codeview / bytes re-checked 12-04, same block as
// velocity_jump.cpp MoriNative). Another build: identify() = 0, every trace fails, Fireman yields.
namespace mori::movement::fr::contract
{
inline constexpr std::uint32_t timestamp = 0x6b04b843;
inline constexpr std::uint32_t image_size = 0x2996000;
inline constexpr std::uint32_t codeview = 0x1f94fec;
inline constexpr std::array<unsigned char,24> build_id{0x52,0x53,0x44,0x53,0xb8,0x8b,0x9b,0x41,0xe2,0x78,0x68,0x48,0x8a,0x21,0x18,0x1a,0xbc,0x98,0x43,0x49,0x3f,0x00,0x00,0x00};
inline constexpr std::uint32_t movement_table = 0x1c11968;
struct Function { std::uint32_t rva; std::array<unsigned char,16> bytes; };
}

namespace mori::movement::fr::native_trace
{
struct Vector { float x{},y{},z{}; };
struct Bounds { Vector mins,maxs; };
struct Hit { float fraction{};Vector normal;bool start_solid{}; };
// Build 14201. Verified against current native callers: GetTraceMask,
// movement-filter(pawn,mask,11), then six-argument TracePlayerBBox on +0x7B0.
inline constexpr contract::Function filter{0x8bdac0, {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x0f}};
inline constexpr contract::Function hull{0x8e0b20, {0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x48,0x8d,0xac}};
inline constexpr contract::Function mask{0x8e11e0, {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x83,0x79,0x38,0x00,0x48,0x8b,0xd9,0x75,0x05}};
inline std::uintptr_t identify()
{
    __try
    {
        const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"client.dll"));
        if(!base)return 0;
        const auto *dos=reinterpret_cast<IMAGE_DOS_HEADER *>(base);
        const auto *pe=reinterpret_cast<IMAGE_NT_HEADERS64 *>(base+dos->e_lfanew);
        if(dos->e_magic!=IMAGE_DOS_SIGNATURE || pe->Signature!=IMAGE_NT_SIGNATURE ||
            pe->FileHeader.TimeDateStamp!=contract::timestamp || pe->OptionalHeader.SizeOfImage!=contract::image_size ||
            std::memcmp(reinterpret_cast<const void *>(base+contract::codeview),contract::build_id.data(),contract::build_id.size()))return 0;
        for(const auto &fn:{filter,hull,mask})
            if(std::memcmp(reinterpret_cast<const void *>(base+fn.rva),fn.bytes.data(),fn.bytes.size()))return 0;
        return base;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
inline bool trace_at(std::uintptr_t base,void *movement,void *pawn,const Vector &start,const Vector &end,const Bounds &bounds,Hit &out)
{
    if(!base || !movement || !pawn)return false;
    __try
    {
        if(*static_cast<std::uintptr_t *>(movement)!=base+contract::movement_table ||
            *reinterpret_cast<void **>(static_cast<char *>(movement)+0x38)!=pawn)return false;
        alignas(16) unsigned char filter_data[0x48]{};
        alignas(16) unsigned char result[0x110]{};
        const auto collision_mask=reinterpret_cast<std::uint64_t (*)(void *)>(base+mask.rva)(movement);
        reinterpret_cast<void (*)(void *,void *,std::uint64_t,int)>(base+filter.rva)(filter_data,pawn,collision_mask,11);
        reinterpret_cast<void (*)(void *,void *,const Vector *,const Vector *,const Bounds *,void *)>(base+hull.rva)(
            static_cast<char *>(movement)+0x7b0,result,&start,&end,&bounds,filter_data);
        std::memcpy(&out.fraction,result+0xac,4);std::memcpy(&out.normal,result+0x90,12);
        std::memcpy(&out.start_solid,result+0xbb,1);
        return std::isfinite(out.fraction) && out.fraction>=0 && out.fraction<=1 &&
            std::isfinite(out.normal.x) && std::isfinite(out.normal.y) && std::isfinite(out.normal.z);
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline bool trace(void *movement,void *pawn,const Vector &start,const Vector &end,const Bounds &bounds,Hit &out)
{
    static const auto base=identify();
    return trace_at(base,movement,pawn,start,end,bounds,out);
}
}

namespace mori::movement::fr::ladder_trace
{
namespace nt=native_trace;
// Build 14201 native LadderMove: filter(pawn, 0x100, 11), the shared
// six-argument hull trace, then IsLadder(movement, trace) only for fraction < 1.
inline constexpr contract::Function predicate{0x8de240, {0x48,0x83,0xec,0x28,0xf3,0x0f,0x10,0x82,0x98,0x00,0x00,0x00,0x0f,0x2e,0x05,0xa1}};
struct Hit
{
    float fraction{};
    // Hull-origin endpoint, not a surface contact point.
    Vec point{},normal{};
    bool start_solid{},ladder{};
};
inline bool finite(Vec v)
{
    return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);
}
inline std::uintptr_t identify()
{
    const auto base=nt::identify();
    if(!base)return 0;
    __try
    {
        return std::memcmp(reinterpret_cast<const void *>(base+predicate.rva),
            predicate.bytes.data(),predicate.bytes.size())?0:base;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
inline bool trace_at(std::uintptr_t base,void *movement,void *pawn,Vec start,Vec end,Vec half,Hit &out)
{
    out={};
    if(!base||!movement||!pawn||!finite(start)||!finite(end)||!finite(half)||
        half.x<0||half.y<0||half.z<0)return false;
    __try
    {
        if(*static_cast<std::uintptr_t *>(movement)!=base+contract::movement_table||
            *reinterpret_cast<void **>(static_cast<char *>(movement)+0x38)!=pawn)return false;
        alignas(16) unsigned char filter_data[0x48]{};
        alignas(16) unsigned char result[0x110]{};
        const nt::Vector from{start.x,start.y,start.z},to{end.x,end.y,end.z};
        const nt::Bounds bounds{{-half.x,-half.y,0},{half.x,half.y,half.z}};
        reinterpret_cast<void (*)(void *,void *,std::uint64_t,int)>(base+nt::filter.rva)(
            filter_data,pawn,0x100,11);
        reinterpret_cast<void (*)(void *,void *,const nt::Vector *,const nt::Vector *,
            const nt::Bounds *,void *)>(base+nt::hull.rva)(
                static_cast<char *>(movement)+0x7b0,result,&from,&to,&bounds,filter_data);
        Hit hit{};
        std::memcpy(&hit.fraction,result+0xac,4);
        std::memcpy(&hit.normal,result+0x90,12);
        std::memcpy(&hit.start_solid,result+0xbb,1);
        if(!std::isfinite(hit.fraction)||hit.fraction<0||hit.fraction>1||!finite(hit.normal))return false;
        hit.point={start.x+(end.x-start.x)*hit.fraction,start.y+(end.y-start.y)*hit.fraction,
            start.z+(end.z-start.z)*hit.fraction};
        if(!finite(hit.point))return false;
        if(hit.fraction<1)
            hit.ladder=reinterpret_cast<bool (*)(void *,void *)>(base+predicate.rva)(movement,result);
        out=hit;
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline bool trace(void *movement,void *pawn,Vec start,Vec end,Vec half,Hit &out)
{
    static const auto base=identify();
    return trace_at(base,movement,pawn,start,end,half,out);
}
}
